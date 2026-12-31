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

/// What a cooked movie starts with, before the bytes of its pictures' file and
/// then of its sound file: its length, when each track plays, and how many of
/// those bytes are the pictures'.
constexpr std::size_t kTimingSize = 3 * sizeof(double);
constexpr std::size_t kCookedStart = sizeof(double) + 2 * kTimingSize + sizeof(std::uint64_t);

void WriteTiming(Core::BitWriter &writer, const TrackTiming &timing)
{
    writer.WriteDouble(timing.start);
    writer.WriteDouble(timing.stretch);
    writer.WriteDouble(timing.repeatEvery);
}

TrackTiming ReadTiming(Core::BitReader &reader)
{
    TrackTiming timing;
    timing.start = reader.ReadDouble();
    timing.stretch = reader.ReadDouble();
    timing.repeatEvery = reader.ReadDouble();
    return timing;
}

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

std::vector<std::byte> WriteMovie(const MovieFile &movie)
{
    Core::BitWriter writer{kCookedStart + movie.bytes.size() + movie.sound.size()};
    writer.WriteDouble(movie.seconds);
    WriteTiming(writer, movie.videoTiming);
    WriteTiming(writer, movie.soundTiming);
    writer.WriteUInt64(movie.bytes.size());
    writer.WriteBytes(movie.bytes);
    writer.WriteBytes(movie.sound);
    return {writer.Data().begin(), writer.Data().end()};
}

std::expected<MovieFile, Core::AssetError> ReadCookedMovie(std::span<const std::byte> payload)
{
    Core::BitReader reader{payload};
    const double seconds = reader.ReadDouble();
    const TrackTiming videoTiming = ReadTiming(reader);
    const TrackTiming soundTiming = ReadTiming(reader);
    const std::uint64_t pictureBytes = reader.ReadUInt64();
    if (reader.Failed() || pictureBytes > payload.size() - kCookedStart)
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::CorruptAsset, "it ends too early"});
    }
    const Bytes files = payload.subspan(kCookedStart);
    std::expected<MovieFile, Core::AssetError> movie = ReadMovie(files.first(pictureBytes));
    if (!movie)
    {
        return movie;
    }
    const Bytes sound = files.subspan(pictureBytes);
    movie->sound.assign(sound.begin(), sound.end());
    movie->seconds = seconds;
    movie->videoTiming = videoTiming;
    movie->soundTiming = soundTiming;
    movie->hasSound = movie->hasSound || !sound.empty();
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

namespace
{

/// The pictures of a file, at the times they have in a movie they are a track of.
class TrackReader final : public MovieReader
{
  public:
    TrackReader(std::unique_ptr<MovieReader> file, const TrackTiming &timing, double movieSeconds)
        : _file(std::move(file)), _timing(timing), _movieSeconds(movieSeconds)
    {
    }

    [[nodiscard]] std::optional<double> Next() override
    {
        std::optional<double> at = _file->Next();
        if (!at && _timing.repeatEvery > 0.0)
        {
            _file->Rewind();
            ++_timesThrough;
            at = _file->Next();
        }
        if (!at)
        {
            return std::nullopt;
        }
        // The first is up from the movie's beginning, however late the track
        // starts, so that there is always a picture.
        const double shownAt = std::exchange(_isFirst, false)
                                   ? 0.0
                                   : _timing.start + _timesThrough * _timing.repeatEvery + *at * _timing.stretch;
        return shownAt < _movieSeconds ? std::optional<double>{shownAt} : std::nullopt;
    }

    void CopyTo(Image::DecodedImage &image) override { _file->CopyTo(image); }

    void Rewind() override
    {
        _file->Rewind();
        _timesThrough = 0.0;
        _isFirst = true;
    }

  private:
    std::unique_ptr<MovieReader> _file;
    TrackTiming _timing;
    double _movieSeconds;
    double _timesThrough = 0.0;
    bool _isFirst = true;
};

std::unique_ptr<MovieReader> OpenFile(const MovieFile &movie)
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

/// How many samples @p seconds of sound take, whole frames of them.
std::ptrdiff_t SamplesIn(double seconds)
{
    return static_cast<std::ptrdiff_t>(std::llround(seconds * static_cast<double>(Audio::kSampleRate))) *
           static_cast<std::ptrdiff_t>(Audio::kChannelCount);
}

/// @p clip made to take @p stretch times as long, by playing it at another speed.
Audio::PcmClip Stretch(const Audio::PcmClip &clip, double stretch)
{
    const double rate = static_cast<double>(Audio::kSampleRate) / stretch;
    return Audio::ConvertClip(clip.samples, static_cast<std::uint32_t>(std::llround(std::max(rate, 1.0))));
}

/// Writes @p clip into @p movie from sample @p start on, as much of it as fits.
void Lay(std::span<const float> clip, std::ptrdiff_t start, std::span<float> movie)
{
    const std::ptrdiff_t leftOut = std::min(std::max<std::ptrdiff_t>(-start, 0), std::ssize(clip));
    const std::ptrdiff_t at = std::clamp<std::ptrdiff_t>(start, 0, std::ssize(movie));
    const std::ptrdiff_t count = std::min(std::ssize(clip) - leftOut, std::ssize(movie) - at);
    std::copy_n(clip.begin() + leftOut, count, movie.begin() + at);
}

} // namespace

std::unique_ptr<MovieReader> OpenMovie(const MovieFile &movie)
{
    std::unique_ptr<MovieReader> file = OpenFile(movie);
    // A file on its own has the times its movie has already.
    if (file == nullptr || movie.sound.empty())
    {
        return file;
    }
    return std::make_unique<TrackReader>(std::move(file), movie.videoTiming, movie.seconds);
}

std::optional<Audio::PcmClip> DecodeSound(const MovieFile &movie)
{
    if (!movie.hasSound)
    {
        return std::nullopt;
    }
    Audio::PcmClip track = DecodeSamples(movie);
    const TrackTiming &timing = movie.soundTiming;
    if (timing.stretch != 1.0)
    {
        track = Stretch(track, timing.stretch);
    }
    Audio::PcmClip sound;
    sound.samples.resize(static_cast<std::size_t>(SamplesIn(movie.seconds)), 0.f);
    Lay(track.samples, SamplesIn(timing.start), sound.samples);
    if (timing.repeatEvery > 0.0)
    {
        for (double start = timing.start + timing.repeatEvery; start < movie.seconds; start += timing.repeatEvery)
        {
            Lay(track.samples, SamplesIn(start), sound.samples);
        }
    }
    return sound;
}

} // namespace Assisi::Movie
