/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Geometry/GroundMaskImport.hpp>

#include <Assisi/Image/Decode.hpp>

#include <utility>

namespace Assisi::Geometry
{

std::expected<GroundMask, Core::AssetError> ImportGroundMask(std::span<const std::byte> file)
{
    std::expected<Image::Grey8Image, Core::AssetError> image =
        Image::DecodeGrey8(file, Image::ImageExtent{.width = kMaxGroundMaskSize, .height = kMaxGroundMaskSize});
    if (!image)
    {
        return std::unexpected(image.error());
    }
    if (image->width != image->height)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::UnsupportedEncoding, "a ground mask's image must be square"});
    }
    return MakeGroundMask(std::move(image->texels), image->width);
}

} // namespace Assisi::Geometry
