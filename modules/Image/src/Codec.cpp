/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Image/Codec.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <optional>
#include <vector>

namespace
{
/// The largest buffer stb_image may grow to during the current Decode.
///
/// stb doubles a buffer for as long as the compressed data keeps unpacking, so
/// without this a small file whose header claims one pixel could take gigabytes.
thread_local std::size_t tGrowthLimit = 0;

/// realloc, refusing to pass tGrowthLimit. stb reports the null as a failure.
void *GrowWithinLimit(void *buffer, std::size_t size)
{
    return size > tGrowthLimit ? nullptr : std::realloc(buffer, size);
}
} // namespace

/* A private copy of stb_image that reads only PNG and only from memory, so a
   game ships no other decoder and this copy cannot clash with the full one
   Decode.cpp builds. Failure strings are off because stb writes one of them into
   a buffer every thread shares. */
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_FAILURE_STRINGS
#define STBI_MALLOC(size) std::malloc(size)
#define STBI_REALLOC(buffer, size) GrowWithinLimit(buffer, size)
#define STBI_FREE(buffer) std::free(buffer)
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>

namespace Assisi::Image
{
namespace
{
using Bytes = std::span<const std::byte>;

constexpr std::array<std::uint8_t, 8> kPngSignature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};

/// A PNG's first chunk is its header, IHDR: a four-byte length, this tag, then
/// the width and the height.
constexpr std::array<std::uint8_t, 4> kPngHeaderTag{'I', 'H', 'D', 'R'};
constexpr std::size_t kPngHeaderTagOffset = kPngSignature.size() + sizeof(std::uint32_t);
constexpr std::size_t kPngWidthOffset = kPngHeaderTagOffset + kPngHeaderTag.size();
constexpr std::size_t kPngHeightOffset = kPngWidthOffset + sizeof(std::uint32_t);
constexpr std::size_t kPngExtentEnd = kPngHeightOffset + sizeof(std::uint32_t);

/// Bytes per texel of the widest PNG there is: four 16-bit channels.
constexpr std::size_t kPngWidestTexelBytes = 8;

/// stb gathers a PNG's compressed data in a buffer that starts at this size.
constexpr std::size_t kStbFirstBufferBytes = 4096;

/// stb doubles a buffer that is too small, so it may hold twice what is needed.
constexpr std::size_t kStbGrowth = 2;

/// Past this many texels, 512 MiB of RGBA8, the sizes stb computes in 32-bit
/// integers can overflow.
constexpr std::uint64_t kMaxStbTexels = std::uint64_t{1} << 27U;

[[nodiscard]] bool HoldsAt(Bytes bytes, std::size_t offset, std::span<const std::uint8_t> expected)
{
    return bytes.size() >= offset + expected.size() &&
           std::ranges::equal(bytes.subspan(offset, expected.size()), expected, {},
                              [](std::byte value) { return std::to_integer<std::uint8_t>(value); });
}

[[nodiscard]] std::uint32_t ReadBigEndian32(Bytes bytes, std::size_t offset)
{
    std::uint32_t value = 0;
    for (const std::byte byte : bytes.subspan(offset, sizeof(std::uint32_t)))
    {
        value = (value << 8U) | std::to_integer<std::uint32_t>(byte);
    }
    return value;
}

[[nodiscard]] std::uint64_t TexelCount(ImageExtent extent)
{
    return std::uint64_t{extent.width} * extent.height;
}

[[nodiscard]] bool HasSignatureOf(ImageFormat format, Bytes bytes)
{
    switch (format)
    {
    case ImageFormat::Png:
        return HoldsAt(bytes, 0, kPngSignature);
    case ImageFormat::Count_:
        break;
    }
    return false;
}

[[nodiscard]] std::optional<ImageFormat> DetectFormat(Bytes bytes)
{
    for (std::uint8_t index = 0; index < static_cast<std::uint8_t>(ImageFormat::Count_); ++index)
    {
        const ImageFormat format = static_cast<ImageFormat>(index);
        if (HasSignatureOf(format, bytes))
        {
            return format;
        }
    }
    return std::nullopt;
}

/// The most either of stb's growing buffers needs for a sound PNG of @p extent
/// in a file of @p fileBytes: the file's compressed data, or its unpacked rows,
/// each of which starts with one byte naming its filter.
[[nodiscard]] std::size_t GrowthLimitFor(ImageExtent extent, std::size_t fileBytes)
{
    const std::size_t rowBytes = std::size_t{extent.width} * kPngWidestTexelBytes + 1;
    return std::max({kStbFirstBufferBytes, kStbGrowth * fileBytes, kStbGrowth * rowBytes * extent.height});
}

[[nodiscard]] std::expected<DecodedImage, Core::AssetError> DecodePng(Bytes bytes, ImageExtent limit)
{
    // stb measures its input in int.
    if (bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::TooLarge, "the PNG file is over 2 GiB"});
    }
    if (bytes.size() < kPngExtentEnd || !HoldsAt(bytes, kPngHeaderTagOffset, kPngHeaderTag))
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::CorruptAsset, "the PNG has no header"});
    }

    const ImageExtent extent{.width = ReadBigEndian32(bytes, kPngWidthOffset),
                             .height = ReadBigEndian32(bytes, kPngHeightOffset)};
    if (extent.width > limit.width || extent.height > limit.height || TexelCount(extent) > kMaxStbTexels)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::TooLarge, "the image has more pixels than the limit allows"});
    }

    tGrowthLimit = GrowthLimitFor(extent, bytes.size());
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc *const pixels =
        stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()), static_cast<int>(bytes.size()), &width,
                              &height, &channels, static_cast<int>(kRgba8BytesPerTexel));
    if (pixels == nullptr)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::CorruptAsset, "the PNG is damaged or cut short"});
    }

    DecodedImage image;
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    image.mips.emplace_back(pixels, pixels + LayoutFor(PixelFormat::Rgba8, image.width, image.height).byteSize);
    stbi_image_free(pixels);
    return image;
}

/// stb's write callback: @p context is the vector the file is gathered in.
void AppendBytes(void *context, void *data, int size)
{
    std::vector<std::byte> &file = *static_cast<std::vector<std::byte> *>(context);
    const std::byte *const first = static_cast<const std::byte *>(data);
    file.insert(file.end(), first, first + size);
}

[[nodiscard]] std::expected<std::vector<std::byte>, Core::AssetError> EncodePng(std::span<const std::uint8_t> rgba,
                                                                                ImageExtent extent)
{
    std::vector<std::byte> file;
    const std::size_t rowPitch = LayoutFor(PixelFormat::Rgba8, extent.width, extent.height).rowPitch;
    if (stbi_write_png_to_func(&AppendBytes, &file, static_cast<int>(extent.width), static_cast<int>(extent.height),
                               static_cast<int>(kRgba8BytesPerTexel), rgba.data(), static_cast<int>(rowPitch)) == 0)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::TooLarge, "not enough memory to encode the image"});
    }
    return file;
}
} // namespace

std::expected<DecodedImage, Core::AssetError> Decode(std::span<const std::byte> bytes, ImageExtent limit) noexcept
{
    const std::optional<ImageFormat> format = DetectFormat(bytes);
    if (format)
    {
        switch (*format)
        {
        case ImageFormat::Png:
            return DecodePng(bytes, limit);
        case ImageFormat::Count_:
            break;
        }
    }
    return std::unexpected(
        Core::AssetError{Core::AssetErrorCode::UnsupportedEncoding, "the bytes are no image format this build reads"});
}

std::expected<std::vector<std::byte>, Core::AssetError> Encode(ImageFormat format, std::span<const std::uint8_t> rgba,
                                                               ImageExtent extent) noexcept
{
    if (TexelCount(extent) > kMaxStbTexels)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::TooLarge, "the image has more pixels than can be encoded"});
    }
    if (TexelCount(extent) == 0 ||
        rgba.size() != LayoutFor(PixelFormat::Rgba8, extent.width, extent.height).byteSize)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::CorruptAsset, "the pixels do not match the image's size"});
    }

    switch (format)
    {
    case ImageFormat::Png:
        return EncodePng(rgba, extent);
    case ImageFormat::Count_:
        break;
    }
    return std::unexpected(
        Core::AssetError{Core::AssetErrorCode::UnsupportedEncoding, "this build does not write that image format"});
}

std::expected<void, Core::AssetError> WriteFile(const std::filesystem::path &path, ImageFormat format,
                                                std::span<const std::uint8_t> rgba, ImageExtent extent) noexcept
{
    const std::expected<std::vector<std::byte>, Core::AssetError> encoded = Encode(format, rgba, extent);
    if (!encoded)
    {
        return std::unexpected(encoded.error());
    }

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char *>(encoded->data()), static_cast<std::streamsize>(encoded->size()));
    file.close();
    if (file.fail())
    {
        return std::unexpected(Core::AssetErrorCode::FileWriteFailed);
    }
    return {};
}

} // namespace Assisi::Image
