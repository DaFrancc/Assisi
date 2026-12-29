/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestGroundRules.cpp
/// @brief One list of rules decides which material is where: by slope and
/// height, by area, along the borders between areas and under painted masks.

#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/Geometry/GroundRules.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <memory>
#include <vector>

using namespace Assisi;
using Geometry::GroundBorder;
using Geometry::GroundEdge;
using Geometry::GroundInputs;
using Geometry::GroundMap;
using Geometry::GroundMask;
using Geometry::GroundPoint;
using Geometry::GroundRange;
using Geometry::GroundRule;
using Geometry::Heightmap;

namespace
{

/// A metre between points and between heights, so both are counted in metres.
constexpr uint32_t kSize = 129u;
constexpr float kWidth = 128.0f;
constexpr uint32_t kMiddle = 64u;
/// Metres a stored step is worth.
constexpr float kPerStored = 0.01f;

constexpr uint8_t kGrass = 3u;
constexpr uint8_t kRock = 7u;
constexpr uint8_t kSand = 11u;

/// Ground that rises @p metres each step east of the middle, and is level west
/// of it.
std::shared_ptr<const Heightmap> Ramp(float metres)
{
    std::vector<uint16_t> heights;
    for (uint32_t index = 0; index < kSize * kSize; ++index)
    {
        const uint32_t x = index % kSize;
        const float height = x > kMiddle ? static_cast<float>(x - kMiddle) * metres : 0.0f;
        heights.push_back(static_cast<uint16_t>(std::lround(height / kPerStored)));
    }
    std::expected<Heightmap, Core::AssetError> heightmap = Geometry::MakeHeightmap(std::move(heights), kSize);
    REQUIRE(heightmap.has_value());
    return std::make_shared<const Heightmap>(*std::move(heightmap));
}

/// A mask @p size cells wide holding @p west in its western half and @p east in
/// its eastern.
std::shared_ptr<const GroundMask> Halves(uint8_t west, uint8_t east, uint32_t size = 128u)
{
    GroundMask mask{.greys = {}, .size = size};
    for (uint32_t index = 0; index < size * size; ++index)
    {
        mask.greys.push_back(index % size < size / 2u ? west : east);
    }
    return std::make_shared<const GroundMask>(std::move(mask));
}

GroundInputs Inputs(std::shared_ptr<const Heightmap> heightmap, std::vector<GroundRule> rules)
{
    GroundInputs inputs;
    inputs.rules.rules = std::move(rules);
    inputs.rules.borders.resize(1u);
    inputs.heightmap = std::move(heightmap);
    inputs.width = kWidth;
    inputs.heightRange = Geometry::kHeightmapMaxHeight * kPerStored;
    inputs.size = kSize;
    return inputs;
}

/// Grass west of the middle and sand east of it, with @p border between.
GroundInputs TwoAreas(const GroundBorder &border)
{
    GroundInputs inputs = Inputs(Ramp(0.0f), {GroundRule{.region = 0u, .material = kGrass},
                                              GroundRule{.region = 1u, .material = kSand},
                                              GroundRule{.region = 2u, .material = kRock}});
    inputs.areas = Halves(40u, 90u);
    inputs.rules.areaRegions = 2u;
    inputs.rules.regionOfGrey[90] = 1u;
    inputs.rules.borders.assign(4u, border);
    return inputs;
}

/// How much of @p material is at (@p x, @p z), from 0 to 1.
float ShareOf(const GroundMap &map, uint8_t material, uint32_t x, uint32_t z = kMiddle)
{
    const GroundPoint point = map.At(x, z);
    const float second = static_cast<float>(point.secondShare) / 255.0f;
    return (point.first == material ? 1.0f - second : 0.0f) + (point.second == material ? second : 0.0f);
}

GroundMap Built(const GroundInputs &inputs)
{
    return Geometry::BuildGroundMap(inputs, nullptr);
}

} // namespace

TEST_CASE("Steep ground takes the material its rule gives, and level ground keeps the one under it")
{
    // 45 degrees east of the middle.
    const GroundMap map = Built(Inputs(Ramp(1.0f), {GroundRule{.region = 0u, .material = kGrass},
                                                    GroundRule{.slope = {.low = 40.0f}, .region = 0u,
                                                               .material = kRock}}));
    REQUIRE(map.size == kSize);
    CHECK(ShareOf(map, kGrass, 20u) == 1.0f);
    CHECK(ShareOf(map, kRock, 100u) == 1.0f);
    CHECK(ShareOf(map, kRock, kSize - 1u) == 1.0f);

    const GroundMap gentler = Built(Inputs(Ramp(0.5f), {GroundRule{.region = 0u, .material = kGrass},
                                                        GroundRule{.slope = {.low = 40.0f}, .region = 0u,
                                                                   .material = kRock}}));
    CHECK(ShareOf(gentler, kGrass, 100u) == 1.0f);
}

TEST_CASE("A rule fades in evenly to both sides of where it starts")
{
    const float slope = 45.0f;
    for (const float start : {41.0f, 45.0f, 49.0f})
    {
        CAPTURE(start);
        const GroundMap map =
            Built(Inputs(Ramp(1.0f), {GroundRule{.region = 0u, .material = kGrass},
                                      GroundRule{.slope = {.low = start, .fade = 10.0f}, .region = 0u,
                                                 .material = kRock}}));
        const float rock = ShareOf(map, kRock, 100u);
        CHECK(rock + ShareOf(map, kGrass, 100u) == doctest::Approx(1.0f));
        if (start == slope)
        {
            CHECK(rock == doctest::Approx(0.5f).epsilon(0.02));
        }
        else
        {
            CHECK(rock > 0.0f);
            CHECK(rock < 1.0f);
            CHECK((rock > 0.5f) == (start < slope));
        }
    }
}

TEST_CASE("A rule for a height applies between its ends, in metres")
{
    GroundInputs inputs = Inputs(Ramp(1.0f), {GroundRule{.region = 0u, .material = kGrass},
                                              GroundRule{.height = {.low = 110.0f, .high = 130.0f}, .region = 0u,
                                                         .material = kSand}});
    inputs.lowest = 100.0f;
    const GroundMap map = Built(inputs);
    CHECK(ShareOf(map, kGrass, kMiddle + 8u) == 1.0f);
    CHECK(ShareOf(map, kSand, kMiddle + 12u) == 1.0f);
    CHECK(ShareOf(map, kSand, kMiddle + 28u) == 1.0f);
    CHECK(ShareOf(map, kGrass, kMiddle + 32u) == 1.0f);
}

TEST_CASE("A later rule covers an earlier one")
{
    const GroundRule rock{.slope = {.low = 40.0f}, .region = 0u, .material = kRock};
    const GroundRule sand{.height = {.low = 20.0f}, .region = 0u, .material = kSand};
    const GroundRule grass{.region = 0u, .material = kGrass};
    CHECK(ShareOf(Built(Inputs(Ramp(1.0f), {grass, rock, sand})), kSand, 120u) == 1.0f);
    CHECK(ShareOf(Built(Inputs(Ramp(1.0f), {grass, sand, rock})), kRock, 120u) == 1.0f);
}

TEST_CASE("The same slope takes each area's own material")
{
    const GroundMap map = Built(TwoAreas(GroundBorder{}));
    CHECK(ShareOf(map, kGrass, 10u) == 1.0f);
    CHECK(ShareOf(map, kGrass, kMiddle - 1u) == 1.0f);
    CHECK(ShareOf(map, kSand, kMiddle + 1u) == 1.0f);
    CHECK(ShareOf(map, kSand, 120u) == 1.0f);
}

TEST_CASE("A border drawn as a line falls between points without following their rows")
{
    // A border at a slant, which a map with no mixing could only step along.
    GroundInputs inputs = TwoAreas(GroundBorder{});
    GroundMask mask{.greys = {}, .size = 128u};
    for (uint32_t index = 0; index < 128u * 128u; ++index)
    {
        mask.greys.push_back(index % 128u < 32u + index / 128u / 4u ? 40u : 90u);
    }
    inputs.areas = std::make_shared<const GroundMask>(std::move(mask));
    const GroundMap map = Built(inputs);
    uint32_t mixed = 0u;
    for (uint32_t z = 0; z < kSize; ++z)
    {
        for (uint32_t x = 0; x < kSize; ++x)
        {
            const float share = ShareOf(map, kSand, x, z);
            mixed += share > 0.0f && share < 1.0f ? 1u : 0u;
        }
    }
    // One on every row, and no more than two.
    CHECK(mixed >= kSize);
    CHECK(mixed <= 2u * kSize);
}

TEST_CASE("A border mixes over its width, half on each side, and no further")
{
    const GroundMap map = Built(TwoAreas(GroundBorder{.edge = GroundEdge{.width = 20.0f}}));
    CHECK(ShareOf(map, kGrass, kMiddle - 11u) == 1.0f);
    CHECK(ShareOf(map, kGrass, kMiddle - 5u) > 0.6f);
    CHECK(ShareOf(map, kGrass, kMiddle - 5u) < 1.0f);
    CHECK(ShareOf(map, kGrass, kMiddle) == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(ShareOf(map, kSand, kMiddle + 5u) == doctest::Approx(ShareOf(map, kGrass, kMiddle - 5u)).epsilon(0.02));
    CHECK(ShareOf(map, kSand, kMiddle + 11u) == 1.0f);
}

TEST_CASE("A border that wanders stays one line, within its reach and off the straight")
{
    constexpr float kWander = 12.0f;
    constexpr float kMix = 8.0f;
    const GroundMap map = Built(TwoAreas(GroundBorder{.edge = GroundEdge{.width = kMix, .wander = kWander}}));
    // The steepest an even mix over kMix metres can be, and what the wandering
    // line can add to it.
    constexpr float kMostStep = 0.45f;
    uint32_t westmost = kSize;
    uint32_t eastmost = 0u;
    for (uint32_t z = 0; z < kSize; ++z)
    {
        float before = ShareOf(map, kGrass, 0u, z);
        for (uint32_t x = 1; x < kSize; ++x)
        {
            const float share = ShareOf(map, kGrass, x, z);
            REQUIRE(std::abs(share - before) < kMostStep);
            if (before >= 0.5f && share < 0.5f)
            {
                westmost = std::min(westmost, x);
                eastmost = std::max(eastmost, x);
            }
            before = share;
        }
    }
    CHECK(eastmost - westmost > 6u);
    CHECK(static_cast<float>(kMiddle - westmost) <= kWander + 1.0f);
    CHECK(static_cast<float>(eastmost - kMiddle) <= kWander + 1.0f);
}

TEST_CASE("A strip lies along a border, reaching as far into each side")
{
    const GroundMap map = Built(TwoAreas(GroundBorder{.edge = {}, .stripReach = 10.0f, .strip = 2u}));
    CHECK(ShareOf(map, kGrass, kMiddle - 11u) == 1.0f);
    CHECK(ShareOf(map, kRock, kMiddle - 9u) == 1.0f);
    CHECK(ShareOf(map, kRock, kMiddle) == 1.0f);
    CHECK(ShareOf(map, kRock, kMiddle + 9u) == 1.0f);
    CHECK(ShareOf(map, kSand, kMiddle + 11u) == 1.0f);

    // With an edge of its own on each side.
    const GroundMap soft =
        Built(TwoAreas(GroundBorder{.edge = {.width = 6.0f}, .stripReach = 10.0f, .strip = 2u}));
    CHECK(ShareOf(soft, kRock, kMiddle - 10u) == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(ShareOf(soft, kGrass, kMiddle - 10u) == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(ShareOf(soft, kSand, kMiddle + 10u) == doctest::Approx(0.5f).epsilon(0.02));
}

TEST_CASE("The border nearest a point is found whichever way it lies")
{
    // One cell of sand in the middle of grass, with a border as wide as a reach
    // measured from it.
    GroundInputs inputs = TwoAreas(GroundBorder{.edge = {}, .stripReach = 20.0f, .strip = 2u});
    GroundMask mask{.greys = std::vector<uint8_t>(128u * 128u, uint8_t{40u}), .size = 128u};
    mask.greys[64u * 128u + 64u] = 90u;
    inputs.areas = std::make_shared<const GroundMask>(std::move(mask));
    const GroundMap map = Built(inputs);
    uint32_t wrong = 0u;
    for (uint32_t z = 0; z < kSize; ++z)
    {
        for (uint32_t x = 0; x < kSize; ++x)
        {
            const float awayX = std::max({64.0f - static_cast<float>(x), static_cast<float>(x) - 65.0f, 0.0f});
            const float awayZ = std::max({64.0f - static_cast<float>(z), static_cast<float>(z) - 65.0f, 0.0f});
            const float away = std::hypot(awayX, awayZ);
            // Within a point of the strip's edge it is being mixed.
            if (std::abs(away - 20.0f) > 1.0f)
            {
                wrong += (ShareOf(map, kRock, x, z) == 1.0f) != (away < 20.0f) ? 1u : 0u;
            }
        }
    }
    CHECK(wrong == 0u);
}

TEST_CASE("Paint covers every area: white wholly, grey partly, black not at all")
{
    GroundInputs inputs = TwoAreas(GroundBorder{});
    // First in the list, and still over the areas' own.
    inputs.rules.rules.insert(inputs.rules.rules.begin(), GroundRule{.mask = 0u, .material = kRock});
    inputs.masks = {Halves(255u, 102u)};
    const GroundMap map = Built(inputs);
    CHECK(ShareOf(map, kRock, 20u) == 1.0f);
    CHECK(ShareOf(map, kRock, 100u) == doctest::Approx(0.4f).epsilon(0.02));
    CHECK(ShareOf(map, kSand, 100u) == doctest::Approx(0.6f).epsilon(0.02));

    inputs.masks = {Halves(0u, 0u)};
    CHECK(Built(inputs).points == Built(TwoAreas(GroundBorder{})).points);
    // A mask that never loaded paints nothing rather than everything.
    inputs.masks = {nullptr};
    CHECK(Built(inputs).points == Built(TwoAreas(GroundBorder{})).points);
}

TEST_CASE("A coarse mask is smooth between its cells")
{
    GroundInputs inputs = Inputs(Ramp(0.0f), {GroundRule{.region = 0u, .material = kGrass},
                                              GroundRule{.mask = 0u, .material = kRock}});
    inputs.masks = {Halves(0u, 255u, 4u)};
    const GroundMap map = Built(inputs);
    // The two cells either side of the middle have their middles 32 metres
    // apart.
    CHECK(ShareOf(map, kRock, kMiddle - 16u) == doctest::Approx(0.0f));
    CHECK(ShareOf(map, kRock, kMiddle - 8u) == doctest::Approx(0.25f).epsilon(0.02));
    CHECK(ShareOf(map, kRock, kMiddle) == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(ShareOf(map, kRock, kMiddle + 16u) == doctest::Approx(1.0f));
}

TEST_CASE("A point with three materials keeps the two there is most of, in proportion")
{
    GroundInputs inputs = Inputs(Ramp(0.0f), {GroundRule{.region = 0u, .material = kGrass},
                                              GroundRule{.mask = 0u, .material = kSand},
                                              GroundRule{.mask = 1u, .material = kRock}});
    // A tenth rock, then a third of what is left sand: 0.1, 0.3 and 0.6.
    inputs.masks = {Halves(85u, 85u), Halves(26u, 26u)};
    const GroundPoint point = Built(inputs).At(kMiddle, kMiddle);
    CHECK(point.first == kGrass);
    CHECK(point.second == kSand);
    CHECK(static_cast<float>(point.secondShare) / 255.0f == doctest::Approx(1.0f / 3.0f).epsilon(0.02));
}

TEST_CASE("A trace too faint to store leaves its point one material")
{
    // The faintest paint there is, over a rule that is itself a quarter there.
    const GroundRange quarter{.low = 0.25f, .fade = 1.0f};
    GroundInputs inputs = Inputs(Ramp(0.0f), {GroundRule{.region = 0u, .material = kGrass},
                                              GroundRule{.height = quarter, .mask = 0u, .material = kRock}});
    inputs.masks = {Halves(1u, 1u)};
    const GroundPoint point = Built(inputs).At(kMiddle, kMiddle);
    CHECK(point.first == kGrass);
    CHECK(point.second == kGrass);
    CHECK(point.secondShare == 0u);
}

TEST_CASE("Ground is the same worked out by many threads as by one")
{
    Core::JobSystem jobs(3u);
    GroundInputs inputs = TwoAreas(GroundBorder{.edge = {.width = 10.0f, .wander = 8.0f}, .stripReach = 5.0f,
                                                .strip = 2u});
    inputs.heightmap = Ramp(0.7f);
    CHECK(Geometry::BuildGroundMap(inputs, &jobs).points == Built(inputs).points);
}

TEST_CASE("A ground map may be finer or coarser than its heightmap")
{
    for (const uint32_t size : {33u, 513u})
    {
        CAPTURE(size);
        GroundInputs inputs = Inputs(Ramp(1.0f), {GroundRule{.region = 0u, .material = kGrass},
                                                  GroundRule{.slope = {.low = 40.0f}, .region = 0u,
                                                             .material = kRock}});
        inputs.size = size;
        const GroundMap map = Built(inputs);
        REQUIRE(map.points.size() == static_cast<std::size_t>(size) * size);
        const uint32_t quarter = (size - 1u) / 4u;
        CHECK(ShareOf(map, kGrass, quarter, quarter) == 1.0f);
        CHECK(ShareOf(map, kRock, 3u * quarter, quarter) == 1.0f);
    }
}

TEST_CASE("A ground map has the points that put them nearest the spacing asked for")
{
    CHECK(Geometry::GroundMapSizeFor(1024.0f, 1.0f) == 1025u);
    CHECK(Geometry::GroundMapSizeFor(1024.0f, 2.0f) == 513u);
    CHECK(Geometry::GroundMapSizeFor(1300.0f, 1.0f) == 1025u);
    CHECK(Geometry::GroundMapSizeFor(6000.0f, 1.5f) == 4097u);
    CHECK(Geometry::GroundMapSizeFor(6000.0f, 3.0f) == 2049u);
    CHECK(Geometry::GroundMapSizeFor(6000.0f, 0.01f) == Geometry::kMaxGroundMapSize);
    CHECK(Geometry::GroundMapSizeFor(0.01f, 5.0f) == Geometry::kMinGroundMapSize);
}
