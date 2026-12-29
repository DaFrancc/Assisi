/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestGrey16.cpp
/// @brief A 16-bit greyscale PNG decodes to exactly the values it holds, and
/// anything that would lose some of them is refused by name.

#include "support/Grey16Png.hpp"

#include <Assisi/Image/Decode.hpp>

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vector>

using namespace Assisi;

namespace
{

constexpr Image::ImageExtent kRoomy{.width = 64, .height = 64};

/// Three wide and two high, with values that differ only in their low byte.
const std::vector<std::uint16_t> kTexels{0, 1, 2, 32767, 32768, 65535};
constexpr std::uint32_t kWidth = 3;

Core::AssetErrorCode CodeOf(const std::expected<Image::Grey16Image, Core::AssetError> &result)
{
    REQUIRE_FALSE(result.has_value());
    CHECK_FALSE(result.error().detail.empty());
    return result.error().code;
}

} // namespace

TEST_CASE("A 16-bit greyscale PNG keeps every value")
{
    const std::expected<Image::Grey16Image, Core::AssetError> image =
        Image::DecodeGrey16(Testing::MakeGreyPng(kTexels, kWidth), kRoomy);
    REQUIRE(image.has_value());
    CHECK(image->width == kWidth);
    CHECK(image->height == 2u);
    CHECK(image->texels == kTexels);
}

TEST_CASE("An image that is not 16-bit greyscale is refused, not widened")
{
    CHECK(CodeOf(Image::DecodeGrey16(Testing::MakeGreyPng(kTexels, kWidth, Testing::GreyDepth::Eight), kRoomy)) ==
          Core::AssetErrorCode::UnsupportedEncoding);
}

TEST_CASE("A 16-bit image past the limit is refused before it is decoded")
{
    const std::vector<std::byte> file = Testing::MakeGreyPng(kTexels, kWidth);
    CHECK(CodeOf(Image::DecodeGrey16(file, Image::ImageExtent{.width = 2, .height = 64})) ==
          Core::AssetErrorCode::TooLarge);
    CHECK(CodeOf(Image::DecodeGrey16(file, Image::ImageExtent{.width = 64, .height = 1})) ==
          Core::AssetErrorCode::TooLarge);
}

TEST_CASE("A damaged 16-bit image is refused")
{
    std::vector<std::byte> cut = Testing::MakeGreyPng(kTexels, kWidth);
    cut.resize(cut.size() / 2);
    CHECK_FALSE(Image::DecodeGrey16(cut, kRoomy).has_value());

    const std::string_view text = "not an image";
    CHECK_FALSE(Image::DecodeGrey16(std::as_bytes(std::span(text)), kRoomy).has_value());
    CHECK_FALSE(Image::DecodeGrey16({}, kRoomy).has_value());
}
