/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/* Provide stb_image's function bodies in exactly this translation unit. */
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <Assisi/Image/Decode.hpp>
#include <Assisi/Image/Mips.hpp>

#include <Assisi/Core/AssetSystem.hpp>
#include <Assisi/Core/Logger.hpp>

#include <webp/decode.h>
#include <webp/demux.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace Assisi::Image
{

std::expected<ImageExtent, Core::AssetError> ReadImageExtent(std::span<const std::byte> bytes) noexcept
{
    // stb measures its buffer in int.
    if (bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
    {
        return std::unexpected(Core::AssetErrorCode::CorruptAsset);
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    if (stbi_info_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()), static_cast<int>(bytes.size()), &width,
                              &height, &channels) == 0 ||
        width <= 0 || height <= 0)
    {
        return std::unexpected(Core::AssetErrorCode::CorruptAsset);
    }
    return ImageExtent{.width = static_cast<std::uint32_t>(width), .height = static_cast<std::uint32_t>(height)};
}

namespace
{

enum class GreyDepth : std::uint8_t
{
    Eight,
    Sixteen,
};

/// Whether the image in @p bytes is greyscale of @p depth and within @p limit,
/// from its header alone, so a wrong one is refused undecoded.
std::expected<void, Core::AssetError> CheckGrey(std::span<const std::byte> bytes, ImageExtent limit, GreyDepth depth)
{
    // Checks the length fits stb's int, too.
    const std::expected<ImageExtent, Core::AssetError> extent = ReadImageExtent(bytes);
    if (!extent)
    {
        return std::unexpected(extent.error());
    }
    if (extent->width > limit.width || extent->height > limit.height)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::TooLarge, "the image has more pixels than the limit allows"});
    }
    const stbi_uc *const data = reinterpret_cast<const stbi_uc *>(bytes.data());
    const int length = static_cast<int>(bytes.size());
    const bool sixteen = depth == GreyDepth::Sixteen;
    int width = 0;
    int height = 0;
    int channels = 0;
    if (stbi_info_from_memory(data, length, &width, &height, &channels) == 0 || channels != 1 ||
        (stbi_is_16_bit_from_memory(data, length) != 0) != sixteen)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::UnsupportedEncoding,
                             sixteen ? "the image is not 16-bit greyscale" : "the image is not 8-bit greyscale"});
    }
    return {};
}

} // namespace

std::expected<Grey8Image, Core::AssetError> DecodeGrey8(std::span<const std::byte> bytes, ImageExtent limit) noexcept
{
    const std::expected<void, Core::AssetError> grey = CheckGrey(bytes, limit, GreyDepth::Eight);
    if (!grey)
    {
        return std::unexpected(grey.error());
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc *const pixels =
        stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()), static_cast<int>(bytes.size()), &width,
                              &height, &channels, /*desired_channels=*/ 1);
    if (pixels == nullptr)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::CorruptAsset, "the image is damaged or cut short"});
    }

    Grey8Image image;
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    image.texels.assign(pixels, pixels + static_cast<std::size_t>(image.width) * image.height);
    stbi_image_free(pixels);
    return image;
}

std::expected<Grey16Image, Core::AssetError> DecodeGrey16(std::span<const std::byte> bytes, ImageExtent limit) noexcept
{
    const std::expected<void, Core::AssetError> grey = CheckGrey(bytes, limit, GreyDepth::Sixteen);
    if (!grey)
    {
        return std::unexpected(grey.error());
    }
    const stbi_uc *const data = reinterpret_cast<const stbi_uc *>(bytes.data());
    const int length = static_cast<int>(bytes.size());
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_us *const pixels = stbi_load_16_from_memory(data, length, &width, &height, &channels, /*desired_channels=*/ 1);
    if (pixels == nullptr)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::CorruptAsset, "the image is damaged or cut short"});
    }

    Grey16Image image;
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    image.texels.assign(pixels, pixels + static_cast<std::size_t>(image.width) * image.height);
    stbi_image_free(pixels);
    return image;
}

std::expected<DecodedImage, Core::AssetError> DecodeImageFile(const std::filesystem::path &file) noexcept
{
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char *data =
        stbi_load(file.string().c_str(), &width, &height, &channels, static_cast<int>(kRgba8BytesPerTexel));
    if (data == nullptr)
    {
        Core::Log::Error("Image: could not read the image file '{}'", file.string());
        return std::unexpected(Core::AssetErrorCode::FileReadFailed);
    }

    DecodedImage image;
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    BuildMipChain(image, data, /*generateMips=*/ false);

    stbi_image_free(data);
    return image;
}

std::expected<DecodedImage, Core::AssetError> DecodeImage(std::string_view vpath, ColorSpace colorSpace) noexcept
{
    const auto resolved = Core::AssetSystem::Resolve(vpath);
    if (!resolved)
    {
        return std::unexpected(resolved.error());
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char *data =
        stbi_load(resolved->string().c_str(), &width, &height, &channels, static_cast<int>(kRgba8BytesPerTexel));
    if (data == nullptr)
    {
        Core::Log::Error("Image: stbi_load failed for '{}'", vpath);
        return std::unexpected(Core::AssetErrorCode::FileReadFailed);
    }

    DecodedImage image;
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    image.colorSpace = colorSpace;
    BuildMipChain(image, data, /*generateMips=*/true);

    stbi_image_free(data);
    return image;
}

std::expected<DecodedImage, Core::AssetError> DecodeTexture(std::string_view vpath, ColorSpace colorSpace,
                                                            float alphaCutoff) noexcept
{
    std::expected<DecodedImage, Core::AssetError> image = DecodeImage(vpath, colorSpace);
    if (image)
    {
        PreserveAlphaCoverage(*image, alphaCutoff);
    }
    return image;
}

std::expected<std::vector<DecodedImage>, Core::AssetError> DecodeAnimatedWebp(std::string_view vpath,
                                                                              ColorSpace colorSpace) noexcept
{
    const std::expected<std::vector<std::byte>, Core::AssetError> bytes = Core::AssetSystem::ReadBinary(vpath);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }

    WebPData webpData;
    webpData.bytes = reinterpret_cast<const uint8_t *>(bytes->data());
    webpData.size = bytes->size();

    // AnimDecoder composites frame disposal/blending for us and hands back full
    // canvas-sized RGBA frames — exactly what we upload. MODE_RGBA matches our
    // top-down RGBA8 convention (WebP rows are top-down like Vulkan's V=0).
    WebPAnimDecoderOptions options;
    if (!WebPAnimDecoderOptionsInit(&options))
    {
        Core::Log::Error("Image: WebPAnimDecoderOptionsInit failed for '{}'", vpath);
        return std::unexpected(Core::AssetErrorCode::FileReadFailed);
    }
    options.color_mode = MODE_RGBA;
    options.use_threads = 0;

    WebPAnimDecoder *decoder = WebPAnimDecoderNew(&webpData, &options);
    if (decoder == nullptr)
    {
        Core::Log::Error("Image: WebPAnimDecoderNew failed for '{}' (not a valid WebP?)", vpath);
        return std::unexpected(Core::AssetErrorCode::FileReadFailed);
    }

    WebPAnimInfo info;
    if (!WebPAnimDecoderGetInfo(decoder, &info))
    {
        Core::Log::Error("Image: WebPAnimDecoderGetInfo failed for '{}'", vpath);
        WebPAnimDecoderDelete(decoder);
        return std::unexpected(Core::AssetErrorCode::FileReadFailed);
    }

    std::vector<DecodedImage> frames;
    frames.reserve(info.frame_count);
    while (WebPAnimDecoderHasMoreFrames(decoder))
    {
        uint8_t *frameRgba = nullptr; // owned by the decoder; valid only until the next call
        int timestamp = 0;            // milliseconds (unused: playback speed is set by the caller)
        if (!WebPAnimDecoderGetNext(decoder, &frameRgba, &timestamp))
        {
            Core::Log::Warn("Image: WebPAnimDecoderGetNext failed at frame {} of '{}'", frames.size(), vpath);
            break; // keep whatever decoded cleanly rather than dropping the whole animation
        }

        DecodedImage image;
        image.width = info.canvas_width;
        image.height = info.canvas_height;
        image.colorSpace = colorSpace;
        // No mip chain: these are drawn near their native size, and a chain per
        // frame would multiply the (already many) uploads for no visible gain.
        BuildMipChain(image, frameRgba, /*generateMips=*/false);
        frames.push_back(std::move(image));
    }
    WebPAnimDecoderDelete(decoder);

    if (frames.empty())
    {
        Core::Log::Error("Image: decoded no frames from WebP '{}'", vpath);
        return std::unexpected(Core::AssetErrorCode::FileReadFailed);
    }
    return frames;
}

} // namespace Assisi::Image
