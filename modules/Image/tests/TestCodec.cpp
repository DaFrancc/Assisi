/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestCodec.cpp
/// @brief Pixels survive a trip through a PNG in memory, and a file that is
/// damaged, hostile or too large is an error rather than a crash.

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <system_error>
#include <vector>

#include <Assisi/Core/Errors.hpp>
#include <Assisi/Image/Codec.hpp>
#include <Assisi/Image/Image.hpp>

using namespace Assisi;

namespace
{
using Pixels = std::vector<std::uint8_t>;
using Bytes = std::vector<std::byte>;
using Decoded = std::expected<Image::DecodedImage, Core::AssetError>;
using Encoded = std::expected<Bytes, Core::AssetError>;

/// Where a PNG's header keeps the image's width, four bytes with the largest
/// first; the height follows it.
constexpr std::size_t kPngWidthOffset = 16;

/// The bytes a PNG starts with.
constexpr std::size_t kPngSignatureBytes = 8;

/// The checksum a PNG ends with, which the decoder does not read.
constexpr std::size_t kPngChecksumBytes = 4;

/// Colours and alphas that differ from pixel to pixel, among them transparent
/// pixels that still hold a colour.
Pixels VariedPixels(Image::ImageExtent extent)
{
    constexpr std::uint32_t kRedStep = 37;
    constexpr std::uint32_t kGreenStep = 53;
    constexpr std::uint32_t kBlueStep = 11;
    constexpr std::uint32_t kAlphaStep = 51;
    constexpr std::uint32_t kAlphaValues = 6; // 0, 51, ... 255.

    Pixels pixels;
    for (std::uint32_t y = 0; y < extent.height; ++y)
    {
        for (std::uint32_t x = 0; x < extent.width; ++x)
        {
            pixels.push_back(static_cast<std::uint8_t>(x * kRedStep + 1));
            pixels.push_back(static_cast<std::uint8_t>(y * kGreenStep + 1));
            pixels.push_back(static_cast<std::uint8_t>((x + y) * kBlueStep + 1));
            pixels.push_back(static_cast<std::uint8_t>((x + y) % kAlphaValues * kAlphaStep));
        }
    }
    return pixels;
}

Bytes EncodedPng(const Pixels &pixels, Image::ImageExtent extent)
{
    const Encoded png = Image::Encode(Image::ImageFormat::Png, pixels, extent);
    REQUIRE(png.has_value());
    return *png;
}

/// @p png with its header claiming to be @p extent, whatever its data holds.
Bytes ClaimingExtent(Bytes png, Image::ImageExtent extent)
{
    constexpr std::uint32_t kBitsPerByte = 8;
    std::size_t offset = kPngWidthOffset;
    for (const std::uint32_t side : {extent.width, extent.height})
    {
        for (std::uint32_t shift = 32; shift > 0; shift -= kBitsPerByte)
        {
            png[offset] = static_cast<std::byte>(side >> (shift - kBitsPerByte));
            ++offset;
        }
    }
    return png;
}

void CheckRefused(const Decoded &image, Core::AssetErrorCode expected)
{
    REQUIRE_FALSE(image.has_value());
    CHECK(image.error() == expected);
}
} // namespace

TEST_CASE("Pixels encoded as a PNG and decoded again come back the same")
{
    constexpr Image::ImageExtent kExtent{.width = 7, .height = 5};
    const Pixels pixels = VariedPixels(kExtent);

    const Decoded image = Image::Decode(EncodedPng(pixels, kExtent));
    REQUIRE(image.has_value());
    CHECK(image->width == kExtent.width);
    CHECK(image->height == kExtent.height);
    CHECK(image->format == Image::PixelFormat::Rgba8);
    CHECK(image->colorSpace == Image::ColorSpace::Srgb);
    REQUIRE(image->mips.size() == 1);
    CHECK(image->mips[0] == pixels);
}

TEST_CASE("Bytes that are no image format are refused as unsupported")
{
    CheckRefused(Image::Decode({}), Core::AssetErrorCode::UnsupportedEncoding);

    constexpr std::size_t kGarbageBytes = 64;
    const Bytes garbage(kGarbageBytes, std::byte{0x5a});
    CheckRefused(Image::Decode(garbage), Core::AssetErrorCode::UnsupportedEncoding);
}

TEST_CASE("A PNG cut short anywhere is refused as corrupt")
{
    constexpr Image::ImageExtent kExtent{.width = 7, .height = 5};
    const Bytes png = EncodedPng(VariedPixels(kExtent), kExtent);
    for (std::size_t length = kPngSignatureBytes; length < png.size() - kPngChecksumBytes; ++length)
    {
        CAPTURE(length);
        CheckRefused(Image::Decode(std::span{png}.first(length)), Core::AssetErrorCode::CorruptAsset);
    }
}

TEST_CASE("A PNG with any one byte damaged decodes within the limit or is refused")
{
    constexpr Image::ImageExtent kExtent{.width = 7, .height = 5};
    constexpr Image::ImageExtent kLimit{.width = 256, .height = 256};
    const Bytes png = EncodedPng(VariedPixels(kExtent), kExtent);
    for (std::size_t i = 0; i < png.size(); ++i)
    {
        CAPTURE(i);
        Bytes damaged = png;
        damaged[i] = ~damaged[i];
        const Decoded image = Image::Decode(damaged, kLimit);
        if (image)
        {
            CHECK(image->width <= kLimit.width);
            CHECK(image->height <= kLimit.height);
            CHECK(Image::ValidateMipChain(*image));
        }
    }
}

TEST_CASE("An image past the limit on either side is refused, and one at the limit is not")
{
    constexpr Image::ImageExtent kExtent{.width = 64, .height = 32};
    const Bytes png = EncodedPng(VariedPixels(kExtent), kExtent);

    CHECK(Image::Decode(png, kExtent).has_value());
    CheckRefused(Image::Decode(png, {.width = 32, .height = 32}), Core::AssetErrorCode::TooLarge);
    CheckRefused(Image::Decode(png, {.width = 64, .height = 31}), Core::AssetErrorCode::TooLarge);
}

TEST_CASE("An image is refused for its size before its pixels are decoded")
{
    // Decoding would fail as corrupt, since the data holds a single pixel.
    constexpr Image::ImageExtent kPixel{.width = 1, .height = 1};
    constexpr Image::ImageExtent kClaimed{.width = 100000, .height = 100000};
    const Bytes png = ClaimingExtent(EncodedPng(VariedPixels(kPixel), kPixel), kClaimed);

    CheckRefused(Image::Decode(png), Core::AssetErrorCode::TooLarge);
    CheckRefused(Image::Decode(png, kClaimed), Core::AssetErrorCode::TooLarge);
}

TEST_CASE("A small file that unpacks to far more than its size needs is refused")
{
    // Four megabytes of zeros pack into a few kilobytes.
    constexpr Image::ImageExtent kPacked{.width = 1024, .height = 1024};
    const Pixels zeros(Image::LayoutFor(Image::PixelFormat::Rgba8, kPacked.width, kPacked.height).byteSize, 0);
    const Bytes png = EncodedPng(zeros, kPacked);
    REQUIRE(Image::Decode(png).has_value());

    CheckRefused(Image::Decode(ClaimingExtent(png, {.width = 1, .height = 1})), Core::AssetErrorCode::CorruptAsset);
}

TEST_CASE("Pixels that do not match the size given are not encoded")
{
    constexpr Image::ImageExtent kExtent{.width = 7, .height = 5};
    Pixels pixels = VariedPixels(kExtent);
    pixels.pop_back();
    const Encoded shortByOne = Image::Encode(Image::ImageFormat::Png, pixels, kExtent);
    REQUIRE_FALSE(shortByOne.has_value());
    CHECK(shortByOne.error() == Core::AssetErrorCode::CorruptAsset);

    const Encoded empty = Image::Encode(Image::ImageFormat::Png, {}, {});
    REQUIRE_FALSE(empty.has_value());
    CHECK(empty.error() == Core::AssetErrorCode::CorruptAsset);

    // The bytes this size needs overflow 64 bits to zero, the size of no pixels.
    constexpr std::uint32_t kHuge = std::uint32_t{1} << 31U;
    const Encoded huge = Image::Encode(Image::ImageFormat::Png, {}, {.width = kHuge, .height = kHuge});
    REQUIRE_FALSE(huge.has_value());
    CHECK(huge.error() == Core::AssetErrorCode::TooLarge);
}

TEST_CASE("An image file on disk holds exactly the bytes encoding gives")
{
    constexpr Image::ImageExtent kExtent{.width = 7, .height = 5};
    const Pixels pixels = VariedPixels(kExtent);
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "assisi-image-codec.png";
    REQUIRE(Image::WriteFile(path, Image::ImageFormat::Png, pixels, kExtent).has_value());

    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.is_open());
    const std::vector<char> written{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    file.close();
    std::error_code ignored;
    std::filesystem::remove(path, ignored);

    const std::span<const std::byte> writtenBytes = std::as_bytes(std::span{written});
    CHECK(Bytes(writtenBytes.begin(), writtenBytes.end()) == EncodedPng(pixels, kExtent));
}

TEST_CASE("Writing an image into a folder that does not exist fails")
{
    constexpr Image::ImageExtent kExtent{.width = 7, .height = 5};
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "assisi-image-codec-no-such-folder" / "picture.png";
    const std::expected<void, Core::AssetError> written =
        Image::WriteFile(path, Image::ImageFormat::Png, VariedPixels(kExtent), kExtent);
    REQUIRE_FALSE(written.has_value());
    CHECK(written.error() == Core::AssetErrorCode::FileWriteFailed);
}
