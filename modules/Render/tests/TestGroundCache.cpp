/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestGroundCache.cpp
/// @brief The ground kept around the camera: all of it is painted soon after a
/// level loads or the camera is carried off, moving paints only what came into
/// reach and never more than a frame can spare, standing still paints nothing,
/// and what counts as painted has been, at the place it is read from.

#include <doctest/doctest.h>

#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/GroundCache.hpp>
#include <Assisi/Render/GroundCacheGrid.hpp>
#include <Assisi/Render/Material.hpp>

#include <cstdint>
#include <map>
#include <vector>

using namespace Assisi::Render;

namespace
{

const glm::dvec2 kStart(1000.0, 700.0);
/// More frames than painting everything takes.
constexpr int32_t kManyFrames = 64;
/// A run at 60 frames a second, in metres a frame.
constexpr double kRunStep = 8.0 / 60.0;
/// Far faster than what is painted can keep up with.
constexpr double kFlightStep = 5.0;

int64_t Painted(const std::vector<GroundPainting> &paintings)
{
    int64_t texels = 0;
    for (const GroundPainting &painting : paintings)
    {
        texels += painting.texels.Count();
    }
    return texels;
}

/// Follows @p place until all is painted. Returns the frames it took.
int32_t Fill(GroundCacheGrid &grid, glm::dvec2 place)
{
    std::vector<GroundPainting> paintings;
    int32_t frames = 0;
    while (!grid.Whole() && frames < kManyFrames)
    {
        grid.Follow(place, paintings);
        ++frames;
    }
    REQUIRE(grid.Whole());
    return frames;
}

/// Which texel of the ground each block of a level was last painted with, as
/// the wrapped texture would hold it.
class Texture
{
public:
    void Paint(const GroundPainting &painting)
    {
        const GroundTexels &texels = painting.texels;
        CHECK(glm::all(glm::equal(texels.low % kGroundCacheBlock, glm::ivec2(0))));
        CHECK(glm::all(glm::equal(texels.high % kGroundCacheBlock, glm::ivec2(0))));
        for (int32_t z = texels.low.y; z < texels.high.y; z += kGroundCacheBlock)
        {
            for (int32_t x = texels.low.x; x < texels.high.x; x += kGroundCacheBlock)
            {
                _held[KeyOf(painting.level, x, z)] = glm::ivec2(x, z);
            }
        }
    }

    [[nodiscard]] bool Holds(uint32_t level, const GroundTexels &texels) const
    {
        for (int32_t z = texels.low.y; z < texels.high.y; z += kGroundCacheBlock)
        {
            for (int32_t x = texels.low.x; x < texels.high.x; x += kGroundCacheBlock)
            {
                const std::map<int64_t, glm::ivec2>::const_iterator found = _held.find(KeyOf(level, x, z));
                if (found == _held.end() || found->second != glm::ivec2(x, z))
                {
                    return false;
                }
            }
        }
        return true;
    }

private:
    static int64_t KeyOf(uint32_t level, int32_t x, int32_t z)
    {
        const int64_t across = x & (kGroundCacheSize - 1);
        const int64_t down = z & (kGroundCacheSize - 1);
        return (static_cast<int64_t>(level) * kGroundCacheSize + down) * kGroundCacheSize + across;
    }

    std::map<int64_t, glm::ivec2> _held;
};

} // namespace

TEST_CASE("All the ground in reach is painted within a few frames, and then nothing is")
{
    GroundCacheGrid grid;
    CHECK_FALSE(grid.Whole());
    constexpr int32_t kFewFrames = 8;
    CHECK(Fill(grid, kStart) <= kFewFrames);

    std::vector<GroundPainting> paintings;
    grid.Follow(kStart, paintings);
    CHECK(paintings.empty());
    for (uint32_t level = 0; level < kGroundCacheLevels; ++level)
    {
        const GroundTexels &painted = grid.Painted(level);
        CHECK(painted.high - painted.low == glm::ivec2(kGroundCacheSize));
        // The camera is in the middle, but for the steps a level moves in.
        const glm::dvec2 middle = glm::dvec2(painted.low + painted.high) * 0.5 * GroundCacheTexel(level);
        const double most = 0.5 * kGroundCacheStep * GroundCacheTexel(level);
        CHECK(glm::all(glm::lessThanEqual(glm::abs(middle - kStart), glm::dvec2(most))));
    }
}

TEST_CASE("The coarsest level is painted first, so there is always something to show")
{
    GroundCacheGrid grid;
    std::vector<GroundPainting> paintings;
    grid.Follow(kStart, paintings);
    REQUIRE_FALSE(paintings.empty());
    CHECK(paintings.front().level == kGroundCacheLevels - 1u);
    CHECK(paintings.front().texels.Count() == int64_t{kGroundCacheSize} * kGroundCacheSize);
    CHECK(Painted(paintings) <= kGroundCacheFillTexels);
}

TEST_CASE("A run keeps every level whole, and paints little")
{
    GroundCacheGrid grid;
    (void)Fill(grid, kStart);
    constexpr int32_t kFrames = 600;
    const glm::dvec2 step = glm::normalize(glm::dvec2(2.0, -1.0)) * kRunStep;
    std::vector<GroundPainting> paintings;
    bool whole = true;
    bool spared = true;
    int64_t total = 0;
    for (int32_t frame = 1; frame <= kFrames; ++frame)
    {
        paintings.clear();
        grid.Follow(kStart + step * static_cast<double>(frame), paintings);
        whole = whole && grid.Whole();
        spared = spared && Painted(paintings) <= kGroundCacheMovingTexels;
        total += Painted(paintings);
    }
    CHECK(whole);
    CHECK(spared);
    CHECK(total < kGroundCacheMovingTexels * kFrames);
}

TEST_CASE("A flight too fast to keep up with stays within what a frame can spare")
{
    GroundCacheGrid grid;
    (void)Fill(grid, kStart);
    constexpr int32_t kFrames = 60;
    std::vector<GroundPainting> paintings;
    bool spared = true;
    for (int32_t frame = 1; frame <= kFrames; ++frame)
    {
        paintings.clear();
        grid.Follow(kStart + glm::dvec2(kFlightStep * static_cast<double>(frame), 0.0), paintings);
        spared = spared && Painted(paintings) <= kGroundCacheMovingTexels;
    }
    CHECK(spared);
    CHECK_FALSE(grid.Whole());
}

TEST_CASE("What counts as painted is what the texture holds, wherever the camera went")
{
    GroundCacheGrid grid;
    Texture texture;
    // Slow, back again, fast, across the ground's corner where texels count
    // below zero, and somewhere else altogether.
    const std::vector<glm::dvec2> places{{3.0, 3.0},   {3.2, 3.0},   {3.6, 2.5},     {3.1, 3.3},
                                         {-2.0, 1.0},  {-9.0, -6.0}, {-9.5, -6.5},   {4000.0, 10.0},
                                         {4000.3, 9.0}};
    std::vector<GroundPainting> paintings;
    for (const glm::dvec2 &place : places)
    {
        paintings.clear();
        grid.Follow(place, paintings);
        for (const GroundPainting &painting : paintings)
        {
            texture.Paint(painting);
        }
        bool held = true;
        for (uint32_t level = 0; level < kGroundCacheLevels; ++level)
        {
            held = held && texture.Holds(level, grid.Painted(level));
        }
        CHECK(held);
    }
}

TEST_CASE("Carried far off, the ground is painted again as fast as when it loaded")
{
    GroundCacheGrid grid;
    const int32_t atFirst = Fill(grid, kStart);
    const glm::dvec2 faraway = kStart + glm::dvec2(50000.0, 0.0);
    std::vector<GroundPainting> paintings;
    grid.Follow(faraway, paintings);
    CHECK_FALSE(grid.Whole());
    CHECK(Fill(grid, faraway) < atFirst);
}

TEST_CASE("Forgotten ground is painted again")
{
    GroundCacheGrid grid;
    (void)Fill(grid, kStart);
    grid.Forget();
    CHECK_FALSE(grid.Whole());
    CHECK(grid.Painted(0u).Empty());
    std::vector<GroundPainting> paintings;
    grid.Follow(kStart, paintings);
    CHECK_FALSE(paintings.empty());
}

TEST_CASE("Only materials that kept ground stores all of are kept")
{
    CHECK(IsKeepable(MaterialConstants{}));
    MaterialConstants glowing;
    glowing.flags.x = kMaterialFlagHasEmissive;
    CHECK_FALSE(IsKeepable(glowing));
    MaterialConstants clay;
    clay.flags.x = kMaterialFlagEnergyPreservingDiffuse;
    CHECK_FALSE(IsKeepable(clay));
    MaterialConstants tinted;
    tinted.specularColorIor.r = 0.5f;
    CHECK_FALSE(IsKeepable(tinted));
    MaterialConstants dull;
    dull.openPbrParams.y = 0.5f;
    CHECK_FALSE(IsKeepable(dull));

    MaterialConstants steadied;
    CHECK(SpecularAntiAliasingOf(steadied) == 0.0f);
    steadied.flags.x = kMaterialFlagSpecularAntiAliasing;
    CHECK(SpecularAntiAliasingOf(steadied) == steadied.metalRoughOcclusion.w);
}
