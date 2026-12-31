/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include "Formats.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

/* A private copy of stb_image that reads only GIF. stb's own way of reading an
   animation decodes all of it at once, which for a few seconds is hundreds of
   megabytes, so GifReader calls the function below that, which decodes one
   picture. stb is pinned to a commit, so that function cannot change unseen. */
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_GIF
#define STBI_NO_STDIO
#define STBI_NO_FAILURE_STRINGS
#include <stb_image.h>

namespace Assisi::Movie
{

namespace
{

// What a GIF is made of: a header, then blocks up to a trailer.
constexpr std::size_t kHeaderBytes = 13;
constexpr std::size_t kWidthAt = 6;
constexpr std::size_t kHeaderFlagsAt = 10;
constexpr std::uint8_t kPictureBlock = 0x2C;
constexpr std::uint8_t kExtensionBlock = 0x21;
constexpr std::uint8_t kTrailer = 0x3B;
/// The extension that says how the picture after it is shown.
constexpr std::uint8_t kPictureControl = 0xF9;
constexpr std::uint8_t kPictureControlBytes = 4;
/// Where a picture's own header has its flags, past the byte naming the block.
constexpr std::size_t kPictureFlagsAt = 8;
/// Set in either flags when a table of colours follows; the low bits are the
/// power of two of its length, less one.
constexpr std::uint8_t kHasColors = 0x80;
constexpr std::uint8_t kColorCountBits = 0x07;
constexpr std::size_t kBytesPerColor = 3;

/// Walks a GIF's blocks without decoding a picture. Every read past the end
/// gives zero and marks the walk as having run out.
class GifWalk
{
  public:
    explicit GifWalk(Bytes bytes) : _bytes(bytes) {}

    [[nodiscard]] bool RanOut() const { return _at > _bytes.size(); }

    [[nodiscard]] std::uint8_t Byte()
    {
        const std::uint8_t value = _at < _bytes.size() ? std::to_integer<std::uint8_t>(_bytes[_at]) : std::uint8_t{0};
        ++_at;
        return value;
    }

    /// Two bytes, the low one first.
    [[nodiscard]] std::uint32_t Short()
    {
        const std::uint32_t low = Byte();
        const std::uint32_t high = Byte();
        return low | (high << 8U);
    }

    void Skip(std::size_t count) { _at += count; }

    void SkipColors(std::uint8_t flags)
    {
        if ((flags & kHasColors) != 0)
        {
            Skip(kBytesPerColor << ((flags & kColorCountBits) + 1U));
        }
    }

    /// Runs of bytes, each led by its length, up to an empty one.
    void SkipRuns()
    {
        for (std::uint8_t length = Byte(); length != 0 && !RanOut(); length = Byte())
        {
            Skip(length);
        }
    }

  private:
    Bytes _bytes;
    std::size_t _at = 0;
};

/// How long each picture of the GIF in @p bytes is shown, in seconds; nothing
/// when the file is cut short or its blocks make no sense.
std::optional<std::vector<double>> ReadTimes(Bytes bytes)
{
    if (bytes.size() < kHeaderBytes)
    {
        return std::nullopt;
    }
    GifWalk walk{bytes};
    walk.Skip(kHeaderBytes);
    walk.SkipColors(std::to_integer<std::uint8_t>(bytes[kHeaderFlagsAt]));

    // Written in hundredths of a second, ten milliseconds each.
    constexpr std::uint32_t kMillisecondsPerStep = 10;
    std::vector<double> times;
    std::chrono::milliseconds shown{0};
    while (!walk.RanOut())
    {
        const std::uint8_t block = walk.Byte();
        if (block == kTrailer)
        {
            break;
        }
        if (block == kPictureBlock)
        {
            walk.Skip(kPictureFlagsAt);
            walk.SkipColors(walk.Byte());
            walk.Skip(1); // How its codes start out.
            walk.SkipRuns();
            times.push_back(ShownFor(shown));
            continue;
        }
        if (block != kExtensionBlock)
        {
            return std::nullopt;
        }
        if (walk.Byte() == kPictureControl)
        {
            const std::uint8_t length = walk.Byte();
            if (length != kPictureControlBytes)
            {
                return std::nullopt;
            }
            walk.Skip(1); // What happens to it afterwards, which stb reads.
            shown = std::chrono::milliseconds{walk.Short() * kMillisecondsPerStep};
            walk.Skip(1); // Which colour is see-through.
        }
        walk.SkipRuns();
    }
    if (walk.RanOut() || times.empty())
    {
        return std::nullopt;
    }
    return times;
}

/// What a picture asks to happen to it before the next is drawn.
enum class Disposal : std::uint8_t
{
    Unsaid,
    Keep,
    Clear,
    PutBack, ///< Show again what was there before it.
};

/// Decodes one picture over the last, through stb.
class GifReader final : public MovieReader
{
  public:
    GifReader(Bytes bytes, std::vector<double> times) : _times(std::move(times)), _bytes(bytes) { Start(); }
    ~GifReader() override { Release(); }

    GifReader(const GifReader &) = delete;
    GifReader &operator=(const GifReader &) = delete;
    GifReader(GifReader &&) = delete;
    GifReader &operator=(GifReader &&) = delete;

    [[nodiscard]] std::optional<double> Next() override
    {
        if (_next >= _times.size())
        {
            return std::nullopt;
        }
        // stb keeps what was there before the last picture as its background,
        // and clears a picture by showing that again. It is to be see-through
        // instead, whatever was there.
        if (_gif.background != nullptr && LastDisposal() == Disposal::Clear)
        {
            std::memset(_gif.background, 0, PixelBytes());
        }
        int channels = 0;
        // Without a picture to put back it shows its background again, which
        // is that picture.
        const stbi_uc *const picture = stbi__gif_load_next(&_source, &_gif, &channels, STBI_rgb_alpha, nullptr);
        // Its end is a pointer to the source rather than a picture.
        if (picture == nullptr || picture != _gif.out)
        {
            _next = _times.size();
            return std::nullopt;
        }
        const double at = _nextAt;
        _nextAt += _times[_next];
        ++_next;
        return at;
    }

    void CopyTo(Image::DecodedImage &image) override
    {
        MakeRoom(image, static_cast<std::uint32_t>(_gif.w), static_cast<std::uint32_t>(_gif.h));
        std::copy_n(_gif.out, image.mips.front().size(), image.mips.front().begin());
    }

    void Rewind() override
    {
        Release();
        Start();
    }

  private:
    void Start()
    {
        stbi__start_mem(&_source, reinterpret_cast<const stbi_uc *>(_bytes.data()), static_cast<int>(_bytes.size()));
        _gif = {};
        _nextAt = 0.0;
        _next = 0;
    }

    void Release()
    {
        STBI_FREE(_gif.out);
        STBI_FREE(_gif.history);
        STBI_FREE(_gif.background);
        _gif = {};
    }

    [[nodiscard]] std::size_t PixelBytes() const
    {
        return static_cast<std::size_t>(_gif.w) * static_cast<std::size_t>(_gif.h) * Image::kRgba8BytesPerTexel;
    }

    [[nodiscard]] Disposal LastDisposal() const
    {
        constexpr int kDisposalShift = 2;
        constexpr int kDisposalMask = 0x7;
        return static_cast<Disposal>((_gif.eflags >> kDisposalShift) & kDisposalMask);
    }

    stbi__gif _gif{};
    stbi__context _source{};
    std::vector<double> _times;
    Bytes _bytes;
    double _nextAt = 0.0;
    std::size_t _next = 0;
};

} // namespace

Described DescribeGif(Bytes bytes)
{
    // stb counts bytes in an int.
    if (bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
    {
        return std::unexpected(Core::AssetErrorCode::TooLarge);
    }
    const std::optional<std::vector<double>> times = ReadTimes(bytes);
    if (!times)
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::CorruptAsset, "it is not a whole GIF file"});
    }
    MovieFile movie;
    movie.format = MovieFormat::Gif;
    GifWalk size{bytes};
    size.Skip(kWidthAt);
    movie.width = size.Short();
    movie.height = size.Short();
    if (times->size() > 1)
    {
        for (const double time : *times)
        {
            movie.seconds += time;
        }
    }
    return movie;
}

std::unique_ptr<MovieReader> OpenGif(const MovieFile &movie)
{
    std::optional<std::vector<double>> times = ReadTimes(movie.bytes);
    if (!times)
    {
        return nullptr;
    }
    return std::make_unique<GifReader>(movie.bytes, std::move(*times));
}

} // namespace Assisi::Movie
