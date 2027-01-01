/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file MovieTesting.hpp
/// @brief The movies in tests/fixtures, a GIF built in memory, and looking at a
/// decoded picture.

#include <Assisi/Image/Image.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <utility>
#include <vector>

namespace Assisi::Movie::Testing
{

/// @brief The bytes of @p name in @p folder, or empty if it cannot be read.
inline std::vector<std::byte> ReadFixture(std::string_view name, std::string_view folder = ASSISI_MOVIE_FIXTURE_DIR)
{
    std::ifstream file(std::filesystem::path{folder} / name, std::ios::binary);
    const std::vector<char> chars{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    const std::byte *first = reinterpret_cast<const std::byte *>(chars.data());
    return std::vector<std::byte>{first, first + chars.size()};
}

/// @brief The bytes of the sound file @p name.
inline std::vector<std::byte> ReadSoundFixture(std::string_view name)
{
    return ReadFixture(name, ASSISI_AUDIO_FIXTURE_DIR);
}

using Rgba = std::array<std::uint8_t, 4>;

inline constexpr Rgba kRed{255, 0, 0, 255};
inline constexpr Rgba kGreen{0, 255, 0, 255};
inline constexpr Rgba kBlue{0, 0, 255, 255};
inline constexpr Rgba kSeeThrough{0, 0, 0, 0};

/// @brief The pixel of @p image at @p x, @p y.
inline Rgba PixelAt(const Image::DecodedImage &image, std::uint32_t x, std::uint32_t y)
{
    const std::size_t at = (static_cast<std::size_t>(y) * image.width + x) * Image::kRgba8BytesPerTexel;
    Rgba pixel{};
    std::copy_n(image.mips.front().begin() + static_cast<std::ptrdiff_t>(at), pixel.size(), pixel.begin());
    return pixel;
}

/// @brief Whether two colours are the same but for what a lossy encoder changes.
inline bool IsNear(const Rgba &left, const Rgba &right)
{
    constexpr int kTolerance = 12;
    return std::ranges::equal(left, right,
                              [](std::uint8_t a, std::uint8_t b) { return std::abs(a - b) <= kTolerance; });
}

/// The colours a built GIF has, by their place in its table.
enum class GifColor : std::uint8_t
{
    Red,
    Green,
    Blue,
    SeeThrough,
    Count_
};

/// What a GIF picture asks for before the next is drawn, as the file writes it.
enum class GifDisposal : std::uint8_t
{
    Keep = 1,
    Clear = 2,
    PutBack = 3,
};

/// One picture: a rectangle of one colour.
struct GifPicture
{
    GifColor color = GifColor::Red;
    GifDisposal disposal = GifDisposal::Keep;
    std::uint8_t x = 0;
    std::uint8_t y = 0;
    std::uint8_t width = 0;
    std::uint8_t height = 0;
    /// In hundredths of a second.
    std::uint8_t delay = 0;
    /// Whether SeeThrough is see-through in this picture, or a colour like the rest.
    bool hasSeeThrough = true;
};

/// @brief Packs codes of three bits, the lowest first, as GIF does.
class GifCodes
{
  public:
    void Put(std::uint32_t code)
    {
        constexpr std::uint32_t kCodeBits = 3;
        constexpr std::uint32_t kByteBits = 8;
        _pending |= code << _pendingBits;
        _pendingBits += kCodeBits;
        while (_pendingBits >= kByteBits)
        {
            _bytes.push_back(static_cast<std::uint8_t>(_pending));
            _pending >>= kByteBits;
            _pendingBits -= kByteBits;
        }
    }

    [[nodiscard]] std::vector<std::uint8_t> Finish()
    {
        if (_pendingBits > 0)
        {
            _bytes.push_back(static_cast<std::uint8_t>(_pending));
        }
        return std::move(_bytes);
    }

  private:
    std::vector<std::uint8_t> _bytes;
    std::uint32_t _pending = 0;
    std::uint32_t _pendingBits = 0;
};

/// @brief A GIF of @p width by @p height pixels that shows @p pictures.
inline std::vector<std::byte> BuildGif(std::uint8_t width, std::uint8_t height, const std::vector<GifPicture> &pictures)
{
    // Its header, then a table of four colours. Blue is named as the one behind
    // the pictures, which a browser leaves see-through.
    constexpr std::uint8_t kBehind = std::to_underlying(GifColor::Blue);
    std::vector<std::uint8_t> file{'G', 'I', 'F', '8', '9', 'a', width, 0, height, 0, 0x81, kBehind, 0};
    file.insert(file.end(), {255, 0, 0, 0, 255, 0, 0, 0, 255, 9, 9, 9});
    for (const GifPicture &picture : pictures)
    {
        const std::uint8_t flags =
            static_cast<std::uint8_t>((static_cast<std::uint32_t>(std::to_underlying(picture.disposal)) << 2U) |
                                      static_cast<std::uint32_t>(picture.hasSeeThrough));
        file.insert(file.end(), {0x21, 0xF9, 4, flags, picture.delay, 0, std::to_underlying(GifColor::SeeThrough), 0});
        file.insert(file.end(), {0x2C, picture.x, 0, picture.y, 0, picture.width, 0, picture.height, 0, 0, 2});

        // Started over before each two pixels, so that the codes stay three bits
        // long and name colours only.
        constexpr std::uint32_t kStartOver = 4;
        constexpr std::uint32_t kEnd = 5;
        GifCodes codes;
        const std::uint32_t pixels = static_cast<std::uint32_t>(picture.width) * picture.height;
        for (std::uint32_t pixel = 0; pixel < pixels; ++pixel)
        {
            if (pixel % 2 == 0)
            {
                codes.Put(kStartOver);
            }
            codes.Put(std::to_underlying(picture.color));
        }
        codes.Put(kEnd);
        const std::vector<std::uint8_t> packed = codes.Finish();
        file.push_back(static_cast<std::uint8_t>(packed.size()));
        file.insert(file.end(), packed.begin(), packed.end());
        file.push_back(0);
    }
    file.push_back(0x3B);
    const std::byte *first = reinterpret_cast<const std::byte *>(file.data());
    return std::vector<std::byte>{first, first + file.size()};
}

} // namespace Assisi::Movie::Testing
