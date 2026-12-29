/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestHeightmap.cpp
/// @brief Heightmaps are an asset kind: a square 16-bit greyscale PNG of any
/// size cooks into a grid whose quads halve evenly, with the lowest and highest
/// point of every block, and loads back exactly.

#include "../../Image/tests/support/Grey16Png.hpp"

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Geometry/Heightmap.hpp>
#include <Assisi/Geometry/HeightmapImport.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <typeindex>
#include <vector>

using namespace Assisi;
using Geometry::Heightmap;

namespace
{

/// Heights @p size along each side, @p perX higher each step east and @p perZ
/// each step south.
std::vector<uint16_t> Slope(uint32_t size, uint32_t perX, uint32_t perZ)
{
    std::vector<uint16_t> heights;
    for (uint32_t z = 0; z < size; ++z)
    {
        for (uint32_t x = 0; x < size; ++x)
        {
            heights.push_back(static_cast<uint16_t>(x * perX + z * perZ));
        }
    }
    return heights;
}

/// Uneven ground, the same every run.
std::vector<uint16_t> Rough(uint32_t size)
{
    std::vector<uint16_t> heights;
    uint32_t state = 7u;
    for (uint32_t index = 0; index < size * size; ++index)
    {
        state = state * 1664525u + 1013904223u;
        heights.push_back(static_cast<uint16_t>(state >> 16u));
    }
    return heights;
}

Heightmap Made(std::vector<uint16_t> heights, uint32_t size)
{
    std::expected<Heightmap, Core::AssetError> heightmap = Geometry::MakeHeightmap(std::move(heights), size);
    REQUIRE(heightmap.has_value());
    return *std::move(heightmap);
}

const Core::AssetCookStep &CookStep()
{
    const Core::AssetCookStep *step = Core::AssetKindRegistry::Instance().CookStepFor(Geometry::kHeightmapKind);
    REQUIRE(step != nullptr);
    return *step;
}

} // namespace

TEST_CASE("Heightmap is a registered kind that a new .png is not given")
{
    const Core::AssetKindRegistry &registry = Core::AssetKindRegistry::Instance();
    const Core::AssetKind *kind = registry.Find(Geometry::kHeightmapKind);
    REQUIRE(kind != nullptr);
    CHECK(kind->name == Geometry::kHeightmapKindName);
    CHECK(kind->valueType == std::type_index{typeid(Heightmap)});

    const Core::AssetKind *fresh = registry.KindForNewFile(".png");
    CHECK((fresh == nullptr || fresh->id != Geometry::kHeightmapKind));
}

TEST_CASE("A heightmap's side is a power of two and one more")
{
    for (const uint32_t size : {33u, 65u, 1025u, 4097u, 8193u})
    {
        CAPTURE(size);
        CHECK(Geometry::IsHeightmapSize(size));
    }
    for (const uint32_t size : {0u, 1u, 17u, 32u, 64u, 100u, 4096u, 16385u})
    {
        CAPTURE(size);
        CHECK_FALSE(Geometry::IsHeightmapSize(size));
    }
    CHECK_FALSE(Geometry::MakeHeightmap(Slope(64, 1, 1), 64).has_value());
    CHECK_FALSE(Geometry::MakeHeightmap(Slope(64, 1, 1), 65).has_value());
}

TEST_CASE("An image's heightmap has the nearest size it may have")
{
    CHECK(Geometry::HeightmapSizeFor(4096) == 4097u);
    CHECK(Geometry::HeightmapSizeFor(4097) == 4097u);
    CHECK(Geometry::HeightmapSizeFor(1024) == 1025u);
    CHECK(Geometry::HeightmapSizeFor(1100) == 1025u);
    CHECK(Geometry::HeightmapSizeFor(1900) == 2049u);
    CHECK(Geometry::HeightmapSizeFor(8192) == Geometry::kMaxHeightmapSize);
    CHECK(Geometry::HeightmapSizeFor(10) == Geometry::kMinHeightmapSize);
}

TEST_CASE("A block's bounds are its lowest and highest height, edges included")
{
    const uint32_t size = 129;
    const Heightmap heightmap = Made(Rough(size), size);
    REQUIRE(heightmap.bounds.size() == 3u);
    for (uint32_t level = 0; level < heightmap.bounds.size(); ++level)
    {
        const uint32_t side = Geometry::kHeightmapBlockQuads << level;
        const uint32_t across = (size - 1u) / side;
        REQUIRE(heightmap.bounds[level].size() == static_cast<std::size_t>(across) * across);
        for (uint32_t block = 0; block < across * across; ++block)
        {
            const uint32_t west = block % across * side;
            const uint32_t north = block / across * side;
            uint16_t low = heightmap.At(west, north);
            uint16_t high = low;
            for (uint32_t z = north; z <= north + side; ++z)
            {
                for (uint32_t x = west; x <= west + side; ++x)
                {
                    low = std::min(low, heightmap.At(x, z));
                    high = std::max(high, heightmap.At(x, z));
                }
            }
            const Geometry::HeightBounds bounds = heightmap.BoundsOf(level, block % across, block / across);
            CAPTURE(level);
            CAPTURE(block);
            CHECK(bounds.low == low);
            CHECK(bounds.high == high);
        }
    }
}

TEST_CASE("A stored heightmap reads back exactly, and a damaged one is refused")
{
    const uint32_t size = 65;
    const Heightmap heightmap = Made(Rough(size), size);
    const std::vector<std::byte> payload = Geometry::WriteHeightmap(heightmap);
    const std::expected<Heightmap, Core::AssetError> read = Geometry::ReadHeightmap(payload);
    REQUIRE(read.has_value());
    CHECK(read->size == size);
    CHECK(read->heights == heightmap.heights);
    CHECK(read->bounds.size() == heightmap.bounds.size());

    const std::span<const std::byte> whole(payload);
    CHECK_FALSE(Geometry::ReadHeightmap({}).has_value());
    CHECK_FALSE(Geometry::ReadHeightmap(whole.first(3)).has_value());
    CHECK_FALSE(Geometry::ReadHeightmap(whole.first(whole.size() - 1)).has_value());
}

TEST_CASE("Heights at the size they are come through a resample unchanged")
{
    const std::vector<uint16_t> heights = Rough(65);
    CHECK(Geometry::ResampleHeights(heights, 65, 65) == heights);
}

TEST_CASE("An even slope stays even through a resample, out to its edges")
{
    // A step more would run the far corner past the highest height.
    constexpr uint32_t kFrom = 64;
    constexpr uint32_t kPerX = 640;
    constexpr uint32_t kPerZ = 320;
    // The larger has a height halfway along the first gap, which reads furthest
    // past the edge.
    for (const uint32_t to : {65u, 129u})
    {
        CAPTURE(to);
        const std::vector<uint16_t> resampled = Geometry::ResampleHeights(Slope(kFrom, kPerX, kPerZ), kFrom, to);
        REQUIRE(resampled.size() == static_cast<std::size_t>(to) * to);
        const double scale = static_cast<double>(kFrom - 1) / static_cast<double>(to - 1);
        double worst = 0.0;
        for (uint32_t z = 0; z < to; ++z)
        {
            for (uint32_t x = 0; x < to; ++x)
            {
                const double expected = (static_cast<double>(x) * kPerX + static_cast<double>(z) * kPerZ) * scale;
                worst = std::max(worst, std::abs(static_cast<double>(resampled[z * to + x]) - expected));
            }
        }
        CHECK(worst <= 1.0);
    }
}

TEST_CASE("A resample keeps a bump as tall as it was")
{
    // One wave every eight heights, sampled where the two grids disagree most.
    constexpr uint32_t kFrom = 256;
    constexpr uint32_t kTo = 257;
    constexpr double kMiddle = 30000.0;
    constexpr double kTall = 10000.0;
    constexpr double kPerHeight = 2.0 * 3.14159265358979 / 8.0;
    std::vector<uint16_t> heights;
    for (uint32_t index = 0; index < kFrom * kFrom; ++index)
    {
        heights.push_back(static_cast<uint16_t>(std::lround(kMiddle + kTall * std::cos(kPerHeight * (index % kFrom)))));
    }
    const std::vector<uint16_t> resampled = Geometry::ResampleHeights(heights, kFrom, kTo);
    double worst = 0.0;
    for (uint32_t x = 8; x < kTo - 8; ++x)
    {
        const double at = static_cast<double>(x) * (kFrom - 1) / (kTo - 1);
        worst = std::max(worst, std::abs(static_cast<double>(resampled[x]) - (kMiddle + kTall * std::cos(kPerHeight * at))));
    }
    // A straight line between heights falls 760 short of the crest.
    CHECK(worst < 200.0);
}

TEST_CASE("The cook makes a heightmap of a square 16-bit image of any size")
{
    const Core::AssetCookStep &step = CookStep();
    const std::vector<uint16_t> heights = Rough(65);
    const std::expected<std::vector<std::byte>, Core::AssetError> cooked =
        step.cook(Testing::MakeGreyPng(heights, 65), Core::NoCookContext());
    REQUIRE(cooked.has_value());
    const std::expected<Heightmap, Core::AssetError> read = Geometry::ReadHeightmap(*cooked);
    REQUIRE(read.has_value());
    CHECK(read->heights == heights);

    const std::expected<std::vector<std::byte>, Core::AssetError> resized =
        step.cook(Testing::MakeGreyPng(Slope(100, 10, 10), 100), Core::NoCookContext());
    REQUIRE(resized.has_value());
    const std::expected<Heightmap, Core::AssetError> read129 = Geometry::ReadHeightmap(*resized);
    REQUIRE(read129.has_value());
    CHECK(read129->size == 129u);
}

TEST_CASE("The cook refuses an image that is not a square of 16-bit grey, saying which")
{
    const Core::AssetCookStep &step = CookStep();
    const std::vector<uint16_t> heights = Slope(64, 1, 1);

    const std::expected<std::vector<std::byte>, Core::AssetError> oblong =
        step.cook(Testing::MakeGreyPng(heights, 32), Core::NoCookContext());
    REQUIRE_FALSE(oblong.has_value());
    CHECK(oblong.error().code == Core::AssetErrorCode::UnsupportedEncoding);

    const std::expected<std::vector<std::byte>, Core::AssetError> shallow =
        step.cook(Testing::MakeGreyPng(heights, 64, Testing::GreyDepth::Eight), Core::NoCookContext());
    REQUIRE_FALSE(shallow.has_value());
    CHECK(shallow.error().code == Core::AssetErrorCode::UnsupportedEncoding);
    CHECK(shallow.error().detail != oblong.error().detail);
}
