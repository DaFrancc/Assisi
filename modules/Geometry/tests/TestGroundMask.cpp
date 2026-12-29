/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestGroundMask.cpp
/// @brief Ground masks are an asset kind: a square 8-bit greyscale PNG keeps
/// every grey as painted through the cook and back.

#include "../../Image/tests/support/Grey16Png.hpp"

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Geometry/GroundMask.hpp>

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <typeindex>
#include <vector>

using namespace Assisi;
using Geometry::GroundMask;

namespace
{

constexpr uint32_t kSize = 20u;

/// Texels whose high bytes, which are all an 8-bit PNG keeps, take every grey.
std::vector<uint16_t> Texels(std::size_t count)
{
    std::vector<uint16_t> texels;
    for (std::size_t index = 0; index < count; ++index)
    {
        texels.push_back(static_cast<uint16_t>((index % 256u) << 8u));
    }
    return texels;
}

std::expected<std::vector<std::byte>, Core::AssetError> Cook(std::span<const std::byte> file)
{
    const Core::AssetCookStep *step = Core::AssetKindRegistry::Instance().CookStepFor(Geometry::kGroundMaskKind);
    REQUIRE(step != nullptr);
    return step->cook(file, Core::NoCookContext());
}

} // namespace

TEST_CASE("Ground mask is a registered kind that a new .png is not given")
{
    const Core::AssetKindRegistry &registry = Core::AssetKindRegistry::Instance();
    const Core::AssetKind *kind = registry.Find(Geometry::kGroundMaskKind);
    REQUIRE(kind != nullptr);
    CHECK(kind->valueType == std::type_index{typeid(GroundMask)});
    const Core::AssetKind *fresh = registry.KindForNewFile(".png");
    CHECK((fresh == nullptr || fresh->id != Geometry::kGroundMaskKind));
}

TEST_CASE("A cooked ground mask keeps every grey as painted")
{
    const std::vector<uint16_t> texels = Texels(kSize * kSize);
    const std::expected<std::vector<std::byte>, Core::AssetError> cooked =
        Cook(Testing::MakeGreyPng(texels, kSize, Testing::GreyDepth::Eight));
    REQUIRE(cooked.has_value());
    const std::expected<GroundMask, Core::AssetError> mask = Geometry::ReadGroundMask(*cooked);
    REQUIRE(mask.has_value());
    REQUIRE(mask->size == kSize);
    for (uint32_t index = 0; index < kSize * kSize; ++index)
    {
        CHECK(mask->At(index % kSize, index / kSize) == texels[index] >> 8u);
    }

    const std::span<const std::byte> whole(*cooked);
    CHECK_FALSE(Geometry::ReadGroundMask({}).has_value());
    CHECK_FALSE(Geometry::ReadGroundMask(whole.first(whole.size() - 1u)).has_value());
}

TEST_CASE("The cook refuses a ground mask that is not a square of 8-bit grey, saying which")
{
    const std::vector<uint16_t> texels = Texels(kSize * kSize);
    const std::expected<std::vector<std::byte>, Core::AssetError> deep = Cook(Testing::MakeGreyPng(texels, kSize));
    REQUIRE_FALSE(deep.has_value());
    CHECK(deep.error().code == Core::AssetErrorCode::UnsupportedEncoding);
    const std::expected<std::vector<std::byte>, Core::AssetError> oblong =
        Cook(Testing::MakeGreyPng(texels, kSize / 2u, Testing::GreyDepth::Eight));
    REQUIRE_FALSE(oblong.has_value());
    CHECK(oblong.error().code == Core::AssetErrorCode::UnsupportedEncoding);
    CHECK(oblong.error().detail != deep.error().detail);
}
