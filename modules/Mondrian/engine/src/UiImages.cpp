/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/Mondrian/Engine/UiImages.hpp>

#include <Assisi/Core/Logger.hpp>
#include <Assisi/Render/AssetSource.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <utility>
#include <vector>

namespace Assisi::Mondrian::Engine
{
namespace
{

/// The placeholder checkerboard: side in texels, the side of one square, and
/// its two colours as RGBA bytes.
constexpr uint32_t kCheckerSide       = 64;
constexpr uint32_t kCheckerSquareSide = 8;
constexpr std::array<unsigned char, 4> kCheckerLight{240, 240, 240, 255};
constexpr std::array<unsigned char, 4> kCheckerDark{40, 90, 200, 255};

/// The image @p id names, read through @p source, with @p name standing for it
/// in what is logged.
std::optional<Image::DecodedImage> LoadFrom(const Render::AssetSource &source, Core::AssetId id, std::string_view name)
{
    // Asked for as colour, which is how the cook encodes an image no material
    // binds, and how a source image is encoded to match.
    std::expected<Image::DecodedImage, Render::AssetLoadError> image =
        source.LoadTexture(id, Image::ColorSpace::Srgb, Image::PixelFormat::Bc7, /*alphaCutoff=*/ 0.f);
    if (!image)
    {
        Core::Log::Error("Mondrian: the image '{}' could not be loaded ({}).", name, Render::ToString(image.error()));
        return std::nullopt;
    }
    image->colorSpace = Image::ColorSpace::Linear;
    return std::move(*image);
}

/// The installed asset source, or null, logged, with none to load @p name from.
const Render::AssetSource *SourceFor(std::string_view name)
{
    const Render::AssetSource *const source = Render::GetAssetSource();
    if (source == nullptr)
    {
        Core::Log::Error("Mondrian: no asset source is installed to load the image '{}'.", name);
    }
    return source;
}

} // namespace

std::optional<Image::DecodedImage> LoadUiImage(std::string_view vpath)
{
    const Render::AssetSource *const source = SourceFor(vpath);
    if (source == nullptr)
    {
        return std::nullopt;
    }
    const std::expected<Core::AssetId, Render::AssetLoadError> id = source->Resolve(vpath);
    if (!id)
    {
        Core::Log::Error("Mondrian: the image '{}' could not be found ({}).", vpath, Render::ToString(id.error()));
        return std::nullopt;
    }
    return LoadFrom(*source, *id, vpath);
}

std::optional<Image::DecodedImage> LoadUiImage(Core::AssetId id)
{
    const std::string name = id.ToString();
    const Render::AssetSource *const source = SourceFor(name);
    return source == nullptr ? std::nullopt : LoadFrom(*source, id, name);
}

std::optional<Image::DecodedImage> FontAtlasImage(const Font &font)
{
    if (font.atlas.empty())
    {
        Core::Log::Error("Mondrian: a font with no atlas has nothing to upload.");
        return std::nullopt;
    }
    // One level: a distance field is resampled by its own threshold, and a mip
    // averaged from it would move the outline.
    Image::DecodedImage image;
    image.width      = font.atlasWidth;
    image.height     = font.atlasHeight;
    image.format     = Image::PixelFormat::R8;
    image.colorSpace = Image::ColorSpace::Linear;
    image.mips.emplace_back(font.atlas.begin(), font.atlas.end());
    return image;
}

Image::DecodedImage PlaceholderImage()
{
    Image::DecodedImage image;
    image.width      = kCheckerSide;
    image.height     = kCheckerSide;
    image.format     = Image::PixelFormat::Rgba8;
    image.colorSpace = Image::ColorSpace::Linear;

    std::vector<unsigned char> &pixels = image.mips.emplace_back();
    pixels.reserve(static_cast<std::size_t>(kCheckerSide) * kCheckerSide * Image::kRgba8BytesPerTexel);
    for (uint32_t y = 0; y < kCheckerSide; ++y)
    {
        for (uint32_t x = 0; x < kCheckerSide; ++x)
        {
            const bool light = ((x / kCheckerSquareSide) + (y / kCheckerSquareSide)) % 2 == 0;
            const std::array<unsigned char, 4> &texel = light ? kCheckerLight : kCheckerDark;
            pixels.insert(pixels.end(), texel.begin(), texel.end());
        }
    }
    return image;
}

} // namespace Assisi::Mondrian::Engine
