/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include "Formats.hpp"

#include <webp/demux.h>

#include <algorithm>
#include <utility>

namespace Assisi::Movie
{

namespace
{

struct DecoderDeleter
{
    void operator()(WebPAnimDecoder *decoder) const { WebPAnimDecoderDelete(decoder); }
};
using Decoder = std::unique_ptr<WebPAnimDecoder, DecoderDeleter>;

struct DemuxerDeleter
{
    void operator()(WebPDemuxer *demuxer) const { WebPDemuxDelete(demuxer); }
};
using Demuxer = std::unique_ptr<WebPDemuxer, DemuxerDeleter>;

WebPData DataOf(Bytes bytes)
{
    WebPData data;
    data.bytes = reinterpret_cast<const std::uint8_t *>(bytes.data());
    data.size = bytes.size();
    return data;
}

/// Decodes one picture over the last, as libwebp puts them together.
class WebPReader final : public MovieReader
{
  public:
    WebPReader(Decoder decoder, std::uint32_t width, std::uint32_t height)
        : _decoder(std::move(decoder)), _width(width), _height(height)
    {
    }

    [[nodiscard]] std::optional<double> Next() override
    {
        // Given back by the decoder: when this picture ends, not when it starts.
        int endMilliseconds = 0;
        if (!WebPAnimDecoderHasMoreFrames(_decoder.get()) ||
            !WebPAnimDecoderGetNext(_decoder.get(), &_canvas, &endMilliseconds))
        {
            return std::nullopt;
        }
        const double at = _nextAt;
        _nextAt += ShownFor(std::chrono::milliseconds{endMilliseconds - _lastEnd});
        _lastEnd = endMilliseconds;
        return at;
    }

    void CopyTo(Image::DecodedImage &image) override
    {
        MakeRoom(image, _width, _height);
        std::copy_n(_canvas, image.mips.front().size(), image.mips.front().begin());
    }

    void Rewind() override
    {
        WebPAnimDecoderReset(_decoder.get());
        _nextAt = 0.0;
        _lastEnd = 0;
    }

  private:
    Decoder _decoder;
    /// The decoder's own, good until it decodes the next.
    std::uint8_t *_canvas = nullptr;
    double _nextAt = 0.0;
    int _lastEnd = 0;
    std::uint32_t _width;
    std::uint32_t _height;
};

} // namespace

Described DescribeWebP(Bytes bytes)
{
    const WebPData data = DataOf(bytes);
    // Refuses a file that is not all there.
    const Demuxer demuxer{WebPDemux(&data)};
    if (demuxer == nullptr)
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::CorruptAsset, "it is not a whole WebP file"});
    }
    MovieFile movie;
    movie.format = MovieFormat::WebP;
    movie.width = WebPDemuxGetI(demuxer.get(), WEBP_FF_CANVAS_WIDTH);
    movie.height = WebPDemuxGetI(demuxer.get(), WEBP_FF_CANVAS_HEIGHT);

    WebPIterator picture;
    if (WebPDemuxGetI(demuxer.get(), WEBP_FF_FRAME_COUNT) > 1 && WebPDemuxGetFrame(demuxer.get(), 1, &picture))
    {
        do
        {
            movie.seconds += ShownFor(std::chrono::milliseconds{picture.duration});
        } while (WebPDemuxNextFrame(&picture));
        WebPDemuxReleaseIterator(&picture);
    }
    return movie;
}

std::unique_ptr<MovieReader> OpenWebP(const MovieFile &movie)
{
    WebPAnimDecoderOptions options;
    if (!WebPAnimDecoderOptionsInit(&options))
    {
        return nullptr;
    }
    options.color_mode = MODE_RGBA;
    const WebPData data = DataOf(movie.bytes);
    Decoder decoder{WebPAnimDecoderNew(&data, &options)};
    if (decoder == nullptr)
    {
        return nullptr;
    }
    return std::make_unique<WebPReader>(std::move(decoder), movie.width, movie.height);
}

} // namespace Assisi::Movie
