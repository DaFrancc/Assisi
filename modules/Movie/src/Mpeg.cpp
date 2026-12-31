/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include "Formats.hpp"

#include <Assisi/Audio/AudioFormat.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <pl_mpeg.h>

namespace Assisi::Movie
{

namespace
{

struct PlayerDeleter
{
    void operator()(plm_t *player) const { plm_destroy(player); }
};
using Player = std::unique_ptr<plm_t, PlayerDeleter>;

struct DemuxerDeleter
{
    void operator()(plm_demux_t *demuxer) const { plm_demux_destroy(demuxer); }
};
using Demuxer = std::unique_ptr<plm_demux_t, DemuxerDeleter>;

/// The library asks for bytes it may write because it can also fill a buffer of
/// its own. It never writes to memory it is given.
std::uint8_t *Unwritten(Bytes bytes)
{
    return const_cast<std::uint8_t *>(reinterpret_cast<const std::uint8_t *>(bytes.data()));
}

/// The bytes that name what follows them in a video: 0, 0, 1 and one of these.
enum class VideoCode : std::uint8_t
{
    Picture = 0x00,
    Extension = 0xB5, ///< Only in MPEG-2 and later.
};

/// Finds those codes in a video that comes in pieces.
class VideoCodes
{
  public:
    /// Counts what @p piece, the bytes after the last piece's, has.
    void Read(std::span<const std::uint8_t> piece)
    {
        constexpr std::uint32_t kCodeMask = 0xFFFFFF00;
        constexpr std::uint32_t kCodeStart = 0x00000100;
        constexpr std::uint32_t kNameMask = 0xFF;
        for (const std::uint8_t byte : piece)
        {
            _last = (_last << 8U) | byte;
            if ((_last & kCodeMask) != kCodeStart)
            {
                continue;
            }
            const VideoCode code = static_cast<VideoCode>(_last & kNameMask);
            pictures += code == VideoCode::Picture ? 1U : 0U;
            hasExtension = hasExtension || code == VideoCode::Extension;
        }
    }

    std::uint32_t pictures = 0;
    bool hasExtension = false;

  private:
    /// The last four bytes, none of which is part of a code to begin with.
    std::uint32_t _last = 0xFFFFFFFF;
};

/// What walking all of a file's packets finds.
struct Contents
{
    VideoCodes video;
    /// When the file says each starts, in seconds.
    std::optional<double> videoStart;
    std::optional<double> soundStart;
    bool hasSound = false;
};

void NoteStart(std::optional<double> &start, double time)
{
    if (!start && time != PLM_PACKET_INVALID_TS)
    {
        start = time;
    }
}

Contents Walk(plm_demux_t &demuxer)
{
    Contents contents;
    while (const plm_packet_t *const packet = plm_demux_decode(&demuxer))
    {
        if (packet->type == PLM_DEMUX_PACKET_VIDEO_1)
        {
            NoteStart(contents.videoStart, packet->pts);
            contents.video.Read({packet->data, packet->length});
        }
        else if (packet->type == PLM_DEMUX_PACKET_AUDIO_1)
        {
            NoteStart(contents.soundStart, packet->pts);
            contents.hasSound = true;
        }
    }
    return contents;
}

class MpegReader final : public MovieReader
{
  public:
    explicit MpegReader(Player player) : _player(std::move(player)) {}

    [[nodiscard]] std::optional<double> Next() override
    {
        _picture = plm_decode_video(_player.get());
        return _picture != nullptr ? std::optional<double>{_picture->time} : std::nullopt;
    }

    void CopyTo(Image::DecodedImage &image) override
    {
        constexpr unsigned char kOpaque = 255;
        MakeRoom(image, _picture->width, _picture->height);
        std::vector<unsigned char> &texels = image.mips.front();
        // The library writes the colours and leaves the rest as it was.
        std::ranges::fill(texels, kOpaque);
        plm_frame_to_rgba(_picture, texels.data(),
                          static_cast<int>(Image::LayoutFor(image.format, image.width, image.height).rowPitch));
    }

    void Rewind() override { plm_rewind(_player.get()); }

  private:
    Player _player;
    /// The player's own, good until it decodes the next.
    plm_frame_t *_picture = nullptr;
};

Player OpenPlayer(Bytes bytes)
{
    return Player{plm_create_with_memory(Unwritten(bytes), bytes.size(), /*free_when_done=*/0)};
}

} // namespace

Described DescribeMpeg(Bytes bytes)
{
    const Demuxer demuxer{plm_demux_create(
        plm_buffer_create_with_memory(Unwritten(bytes), bytes.size(), /*free_when_done=*/0), /*destroy_when_done=*/1)};
    if (!plm_demux_has_headers(demuxer.get()))
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::UnsupportedEncoding, "the video is not MPEG-1, such as MPEG-2"});
    }
    const Contents contents = Walk(*demuxer);
    if (contents.video.hasExtension)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::UnsupportedEncoding, "the video is MPEG-2 and must be MPEG-1"});
    }

    const Player player = OpenPlayer(bytes);
    const double pictureRate = plm_get_framerate(player.get());
    if (contents.video.pictures == 0 || pictureRate <= 0.0)
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::CorruptAsset, "it holds no video"});
    }
    if (contents.hasSound && plm_get_samplerate(player.get()) == 0)
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::UnsupportedEncoding, "its sound is not MP2"});
    }
    MovieFile movie;
    movie.format = MovieFormat::Mpeg;
    movie.width = static_cast<std::uint32_t>(plm_get_width(player.get()));
    movie.height = static_cast<std::uint32_t>(plm_get_height(player.get()));
    movie.seconds = static_cast<double>(contents.video.pictures) / pictureRate;
    movie.soundTiming.start = contents.soundStart.value_or(0.0) - contents.videoStart.value_or(0.0);
    movie.hasSound = contents.hasSound;
    return movie;
}

std::unique_ptr<MovieReader> OpenMpeg(const MovieFile &movie)
{
    Player player = OpenPlayer(movie.bytes);
    if (player == nullptr)
    {
        return nullptr;
    }
    plm_set_audio_enabled(player.get(), /*enabled=*/0);
    return std::make_unique<MpegReader>(std::move(player));
}

Audio::PcmClip DecodeMpegSound(const MovieFile &movie)
{
    const Player player = OpenPlayer(movie.bytes);
    plm_set_video_enabled(player.get(), /*enabled=*/0);
    std::vector<float> samples;
    while (const plm_samples_t *const piece = plm_decode_audio(player.get()))
    {
        samples.insert(samples.end(), std::begin(piece->interleaved), std::end(piece->interleaved));
    }
    return Audio::ConvertClip(samples, static_cast<std::uint32_t>(plm_get_samplerate(player.get())));
}

} // namespace Assisi::Movie
