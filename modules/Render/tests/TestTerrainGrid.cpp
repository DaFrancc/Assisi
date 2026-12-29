/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestTerrainGrid.cpp
/// @brief The patches ground is drawn with cover it once, meet without cracks
/// from anywhere at any zoom, get finer in a narrow view, and are left out only
/// when none of their ground is in view; and what the shader is handed agrees
/// with the walk that picked them.

#include <doctest/doctest.h>

#include <Assisi/Geometry/Heightmap.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Frustum.hpp>
#include <Assisi/Render/PatchGrid.hpp>
#include <Assisi/Render/TerrainGrid.hpp>
#include <Assisi/Render/TerrainRenderer.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <memory>
#include <utility>
#include <vector>

using namespace Assisi;
using namespace Assisi::Render;

namespace
{

constexpr uint32_t kSize = 1025u;
constexpr double kSpacing = 1.5;
constexpr float kRange = 400.0f;
/// Further than any corner of the map from anywhere near it.
constexpr float kEverything = 1.0e6f;

/// Level ground at height @p low, but for one spike at (@p peak, @p peak).
TerrainPlace Ground(uint32_t size, uint16_t low = 0u, uint32_t peak = 0u, uint16_t high = 0u)
{
    std::vector<uint16_t> heights(static_cast<size_t>(size) * size, low);
    if (high != 0u)
    {
        heights[static_cast<size_t>(peak) * size + peak] = high;
    }
    std::expected<Geometry::Heightmap, Core::AssetError> heightmap = Geometry::MakeHeightmap(std::move(heights), size);
    REQUIRE(heightmap.has_value());
    const double half = 0.5 * kSpacing * static_cast<double>(size - 1u);
    return TerrainPlace{.heightmap = std::make_shared<const Geometry::Heightmap>(*std::move(heightmap)),
                        .corner = glm::dvec3(-half, 20.0, -half),
                        .spacing = kSpacing,
                        .heightRange = kRange};
}

TerrainFrame FrameFrom(const TerrainPlace &place, glm::dvec3 camera, float fovDegrees)
{
    TerrainFrame frame;
    frame.camera = camera;
    frame.rangeScale = TerrainRangeScale(fovDegrees);
    SelectTerrainNodes(place,
                       TerrainGridView{.camera = camera,
                                       .frustumOrigin = camera,
                                       .drawDistance = kEverything,
                                       .rangeScale = frame.rangeScale},
                       0u, frame.nodes);
    frame.bodies.push_back(TerrainBody{.place = place, .nodeCount = static_cast<uint32_t>(frame.nodes.size())});
    return frame;
}

/// How far terrain.vert slides the vertex at @p texel of a patch at @p level,
/// worked out from the constants it is handed as it works it out.
float SlideOf(const TerrainConstants &constants, glm::ivec2 texel, uint32_t level)
{
    const glm::vec2 across =
        glm::vec2(constants.grid) + glm::vec2(texel - glm::ivec2(constants.eye)) * constants.grid.z;
    const float side = static_cast<float>(kPatchQuads << level) * constants.grid.z;
    return PatchMorph(glm::length(glm::vec3(across, constants.heights.z)), constants.grid.w * side);
}

/// Which node covers each of the map's smallest blocks, in rows; checks that
/// exactly one does.
std::vector<const TerrainNode *> CoverOf(const std::vector<TerrainNode> &nodes, uint32_t blocks)
{
    std::vector<const TerrainNode *> cover(static_cast<size_t>(blocks) * blocks, nullptr);
    bool once = true;
    for (const TerrainNode &node : nodes)
    {
        const uint32_t side = 1u << node.level;
        const glm::uvec2 first = glm::uvec2(node.corner) / kPatchQuads;
        for (uint32_t z = first.y; z < first.y + side; ++z)
        {
            for (uint32_t x = first.x; x < first.x + side; ++x)
            {
                once = once && cover[static_cast<size_t>(z) * blocks + x] == nullptr;
                cover[static_cast<size_t>(z) * blocks + x] = &node;
            }
        }
    }
    CHECK(once);
    for (const TerrainNode *node : cover)
    {
        REQUIRE(node != nullptr);
    }
    return cover;
}

/// How many vertices along the side @p fine shares with @p coarse would leave a
/// crack: one of the finer patch's odd vertices not yet wholly slid onto the
/// coarser's, or one of the coarser's that has begun to slide. @p start is the
/// shared side's first vertex and @p along its direction.
uint32_t Cracks(const TerrainConstants &constants, const TerrainNode &fine, const TerrainNode &coarse, glm::ivec2 start,
                glm::ivec2 along)
{
    uint32_t cracks = 0u;
    const int32_t apart = 1 << fine.level;
    for (int32_t index = 0; index <= static_cast<int32_t>(kPatchQuads); ++index)
    {
        const glm::ivec2 texel = start + along * index * apart;
        const bool odd = (index & 1) != 0;
        cracks += (odd ? SlideOf(constants, texel, fine.level) != 1.0f : SlideOf(constants, texel, coarse.level) != 0.0f)
                      ? 1u
                      : 0u;
    }
    return cracks;
}

/// Checks every side of every patch against what is drawn across it.
void CheckNoCracks(const TerrainPlace &place, const TerrainFrame &frame)
{
    const uint32_t blocks = (place.heightmap->size - 1u) / kPatchQuads;
    const std::vector<const TerrainNode *> cover = CoverOf(frame.nodes, blocks);
    const TerrainConstants constants = MakeTerrainConstants(frame.bodies.front(), frame, frame.camera);
    uint32_t cracks = 0u;
    uint32_t joints = 0u;
    int32_t worstStep = 0;
    for (const TerrainNode &node : frame.nodes)
    {
        const int32_t side = static_cast<int32_t>(kPatchQuads << node.level);
        const glm::ivec2 far = node.corner + glm::ivec2(side);
        const std::array<std::pair<glm::ivec2, glm::ivec2>, 4> sides{{{node.corner, glm::ivec2(1, 0)},
                                                                       {glm::ivec2(node.corner.x, far.y), glm::ivec2(1, 0)},
                                                                       {node.corner, glm::ivec2(0, 1)},
                                                                       {glm::ivec2(far.x, node.corner.y), glm::ivec2(0, 1)}}};
        const std::array<glm::ivec2, 4> across{node.corner + glm::ivec2(0, -1), glm::ivec2(node.corner.x, far.y),
                                               node.corner + glm::ivec2(-1, 0), glm::ivec2(far.x, node.corner.y)};
        for (size_t which = 0; which < sides.size(); ++which)
        {
            const glm::ivec2 beyond = across[which];
            const int32_t quads = static_cast<int32_t>(blocks * kPatchQuads);
            if (beyond.x < 0 || beyond.y < 0 || beyond.x >= quads || beyond.y >= quads)
            {
                continue;
            }
            const glm::uvec2 block = glm::uvec2(beyond) / kPatchQuads;
            const TerrainNode &other = *cover[static_cast<size_t>(block.y) * blocks + block.x];
            // Two of one level share every vertex and slide them alike; a finer
            // one across the side checks the joint when its own turn comes.
            if (other.level > node.level)
            {
                worstStep = std::max(worstStep, static_cast<int32_t>(other.level - node.level));
                ++joints;
                cracks += Cracks(constants, node, other, sides[which].first, sides[which].second);
            }
        }
    }
    CHECK(joints > 0u);
    CHECK(worstStep == 1);
    CHECK(cracks == 0u);
}

} // namespace

TEST_CASE("Ground's patches cover it once and meet without cracks, wherever the camera is and however far it is zoomed")
{
    const TerrainPlace place = Ground(kSize);
    const std::vector<glm::dvec3> cameras{glm::dvec3(0.0, 30.0, 0.0),
                                          glm::dvec3(37.3, 21.0, -411.9),
                                          glm::dvec3(-768.0, 100.0, 768.0),
                                          // Above everything the ground can reach.
                                          glm::dvec3(120.7, 520.0, 63.1),
                                          glm::dvec3(-250.2, 700.0, 300.4),
                                          // Off the map's edge.
                                          glm::dvec3(900.0, 50.0, 10.0)};
    for (const glm::dvec3 &camera : cameras)
    {
        for (const float fovDegrees : {90.0f, 60.0f, 35.0f, 20.0f})
        {
            CAPTURE(camera.x);
            CAPTURE(camera.y);
            CAPTURE(fovDegrees);
            CheckNoCracks(place, FrameFrom(place, camera, fovDegrees));
        }
    }
}

TEST_CASE("Ground stays free of cracks as the camera moves a little at a time")
{
    const TerrainPlace place = Ground(kSize);
    constexpr int32_t kSteps = 60;
    // Not a whole share of a patch, so the steps land everywhere within one.
    constexpr double kStep = 1.37;
    for (int32_t step = 0; step < kSteps; ++step)
    {
        const double along = static_cast<double>(step) * kStep;
        CAPTURE(step);
        CheckNoCracks(place, FrameFrom(place, glm::dvec3(-311.0 + along, 60.0 + along, 95.0 - 0.7 * along), 60.0f));
    }
}

TEST_CASE("A narrow view draws ground as finely as if it were nearer, and a wide one no coarser than usual")
{
    CHECK(TerrainRangeScale(kTerrainReferenceFovDegrees) == doctest::Approx(kPatchRangeScale));
    CHECK(TerrainRangeScale(100.0f) == doctest::Approx(kPatchRangeScale));
    // Half the tangent is twice the magnification.
    const float twice = glm::degrees(2.0f * std::atan(0.5f * std::tan(glm::radians(kTerrainReferenceFovDegrees) * 0.5f)));
    CHECK(TerrainRangeScale(twice) == doctest::Approx(2.0f * kPatchRangeScale));
    CHECK(TerrainRangeScale(0.01f) == doctest::Approx(kMaxTerrainZoom * kPatchRangeScale));

    // The patch 600 metres away is finer through a lens.
    const TerrainPlace place = Ground(kSize);
    const uint32_t blocks = (kSize - 1u) / kPatchQuads;
    const glm::dvec3 camera(-600.0, 30.0, 0.0);
    const size_t centre = static_cast<size_t>(blocks / 2u) * blocks + blocks / 2u;
    const TerrainFrame bare = FrameFrom(place, camera, 60.0f);
    const TerrainFrame zoomed = FrameFrom(place, camera, 15.0f);
    CHECK(CoverOf(zoomed.nodes, blocks)[centre]->level < CoverOf(bare.nodes, blocks)[centre]->level);
}

TEST_CASE("The number of patches hardly grows with the map")
{
    const size_t small = FrameFrom(Ground(kSize), glm::dvec3(3.0, 30.0, 4.0), 60.0f).nodes.size();
    const size_t large = FrameFrom(Ground(4097u), glm::dvec3(3.0, 30.0, 4.0), 60.0f).nodes.size();
    CHECK(small < 250u);
    // Four times as wide is two more rings of about fifty, not sixteen times
    // as many.
    CHECK(large < small + 120u);
}

TEST_CASE("Patches past the draw distance are left out")
{
    const TerrainPlace place = Ground(kSize);
    const glm::dvec3 camera(0.0, 30.0, 0.0);
    std::vector<TerrainNode> nodes;
    SelectTerrainNodes(place, TerrainGridView{.camera = camera, .frustumOrigin = camera, .drawDistance = 200.0f}, 3u, nodes);
    REQUIRE_FALSE(nodes.empty());
    CHECK(nodes.size() < FrameFrom(place, camera, 60.0f).nodes.size());
    for (const TerrainNode &node : nodes)
    {
        const double side = static_cast<double>(kPatchQuads << node.level) * kSpacing;
        const glm::dvec2 low = glm::dvec2(node.corner) * kSpacing + glm::dvec2(place.corner.x, place.corner.z);
        const glm::dvec2 nearest = glm::clamp(glm::dvec2(0.0), low, low + side);
        CHECK(glm::length(nearest) < 200.0);
        CHECK(node.terrain == 3u);
    }
}

TEST_CASE("A patch is kept while any of its ground is in view, up to its highest point")
{
    // A lone peak, and a camera off the map's edge aimed at it over the plain.
    constexpr uint32_t kPeak = 512u;
    const TerrainPlace flat = Ground(kSize);
    const TerrainPlace peaked = Ground(kSize, 0u, kPeak, 65535u);
    const glm::dvec3 camera(0.0, 25.0, 900.0);
    const glm::mat4 projection = glm::perspective(glm::radians(20.0f), 1.0f, 0.1f, 5000.0f);
    const glm::mat4 up = glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 395.0f, -900.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const Frustum frustum = Frustum::FromViewProjection(projection * up);
    const TerrainGridView view{
        .camera = camera, .frustumOrigin = camera, .frustum = &frustum, .drawDistance = kEverything};

    std::vector<TerrainNode> nodes;
    SelectTerrainNodes(flat, view, 0u, nodes);
    CHECK(nodes.empty());
    SelectTerrainNodes(peaked, view, 0u, nodes);
    REQUIRE_FALSE(nodes.empty());
    for (const TerrainNode &node : nodes)
    {
        const int32_t side = static_cast<int32_t>(kPatchQuads << node.level);
        const glm::ivec2 peak(static_cast<int32_t>(kPeak));
        CHECK(glm::all(glm::lessThanEqual(node.corner, peak)));
        CHECK(glm::all(glm::greaterThanEqual(node.corner + side, peak)));
    }
}

TEST_CASE("Nothing is drawn of ground with no heightmap")
{
    std::vector<TerrainNode> nodes;
    SelectTerrainNodes(TerrainPlace{}, TerrainGridView{.drawDistance = kEverything}, 0u, nodes);
    CHECK(nodes.empty());
}

TEST_CASE("The shader is told where the ground and its textures are as the camera sees them")
{
    TerrainFrame frame;
    frame.camera = glm::dvec3(100.25, 500.0, -40.5);
    frame.rangeScale = 2.0f * kPatchRangeScale;
    const TerrainBody body{.place = Ground(kSize), .textureSize = 4.0f, .firstMaterial = 9u};
    const glm::dvec3 shadowOrigin(96.0, 480.0, -32.0);
    const TerrainConstants constants = MakeTerrainConstants(body, frame, shadowOrigin);

    // The height the camera is over, and the way to it.
    const glm::dvec2 over = (glm::dvec2(100.25, -40.5) - glm::dvec2(body.place.corner.x, body.place.corner.z)) / kSpacing;
    CHECK(constants.eye.x == static_cast<int32_t>(std::floor(over.x)));
    CHECK(constants.eye.y == static_cast<int32_t>(std::floor(over.y)));
    CHECK(constants.eye.z == static_cast<int32_t>(kSize) - 1);
    CHECK(constants.eye.w == 9);
    const glm::dvec2 found = glm::dvec2(frame.camera.x, frame.camera.z) + glm::dvec2(constants.grid.x, constants.grid.y);
    CHECK(found.x == doctest::Approx(body.place.corner.x + static_cast<double>(constants.eye.x) * kSpacing));
    CHECK(found.y == doctest::Approx(body.place.corner.z + static_cast<double>(constants.eye.y) * kSpacing));

    // 480 m below, 400 m of heights, so 80 m above the highest.
    CHECK(constants.heights.x == doctest::Approx(-480.0f));
    CHECK(constants.heights.y == doctest::Approx(kRange));
    CHECK(constants.heights.z == doctest::Approx(80.0f));

    // The textures stay where they are on the ground as the camera moves.
    const glm::vec2 before = glm::vec2(constants.texturing) + glm::vec2(8.0f, 8.0f) * constants.texturing.z;
    TerrainFrame moved = frame;
    moved.camera += glm::dvec3(1.5, 0.0, -2.5);
    const TerrainConstants after = MakeTerrainConstants(body, moved, shadowOrigin);
    const glm::vec2 same = glm::vec2(after.texturing) + glm::vec2(6.5f, 10.5f) * after.texturing.z;
    const glm::vec2 apart = same - before;
    CHECK(std::abs(apart.x - std::round(apart.x)) < 1.0e-4f);
    CHECK(std::abs(apart.y - std::round(apart.y)) < 1.0e-4f);

    // Those laid on steep ground stay at their height as the camera climbs.
    TerrainFrame higher = frame;
    higher.camera.y += 3.25;
    const TerrainConstants above = MakeTerrainConstants(body, higher, shadowOrigin);
    const float climbed = above.texturing.w - constants.texturing.w - 3.25f * constants.texturing.z;
    CHECK(std::abs(climbed - std::round(climbed)) < 1.0e-4f);

    // No ground map, so none to look up; with one, its points span the ground.
    CHECK(constants.cover.z == 0.0f);
    TerrainBody mapped = body;
    mapped.groundMap = std::make_shared<const Geometry::GroundMap>(Geometry::GroundMap{.points = {}, .size = 257u});
    const TerrainConstants covered = MakeTerrainConstants(mapped, frame, shadowOrigin);
    CHECK(covered.cover.x == doctest::Approx(100.25 - body.place.corner.x));
    CHECK(covered.cover.y == doctest::Approx(-40.5 - body.place.corner.z));
    CHECK(covered.cover.z * static_cast<float>(kSpacing) * static_cast<float>(kSize - 1u) == doctest::Approx(256.0f));

    // Shadows are drawn from their own origin, at an unzoomed view's detail.
    CHECK(glm::vec3(constants.shadow) == glm::vec3(4.25f, 20.0f, -8.5f));
    CHECK(constants.grid.w == doctest::Approx(2.0f * constants.shadow.w));
}

TEST_CASE("Halving heights keeps a slope a slope, and level ground level")
{
    for (const uint32_t size : {33u, 64u, 5u, 2u, 3u})
    {
        CAPTURE(size);
        const std::vector<uint16_t> level(static_cast<size_t>(size) * size, uint16_t{40000u});
        const std::vector<uint16_t> halvedLevel = HalveHeights(level, size);
        REQUIRE(halvedLevel.size() == static_cast<size_t>(size / 2u) * (size / 2u));
        for (const uint16_t height : halvedLevel)
        {
            CHECK(height == 40000u);
        }
    }

    // Each height of the mip stands for the middle of its share of the side.
    constexpr uint32_t kSide = 33u;
    constexpr uint32_t kHalf = kSide / 2u;
    constexpr float kRise = 1000.0f;
    std::vector<uint16_t> slope;
    for (uint32_t index = 0; index < kSide * kSide; ++index)
    {
        slope.push_back(static_cast<uint16_t>(index % kSide * static_cast<uint32_t>(kRise)));
    }
    const std::vector<uint16_t> halved = HalveHeights(slope, kSide);
    for (uint32_t x = 0; x < kHalf; ++x)
    {
        CAPTURE(x);
        const float middle = (static_cast<float>(x) + 0.5f) * static_cast<float>(kSide) / static_cast<float>(kHalf) - 0.5f;
        CHECK(std::abs(static_cast<float>(halved[x]) - middle * kRise) < 0.05f * kRise);
    }
}

TEST_CASE("A patch knows the steepest ground under it, at every level")
{
    constexpr uint32_t kSide = 257u;
    constexpr uint32_t kPeak = 100u;
    constexpr uint16_t kHigh = 6000u;
    const TerrainPlace place = Ground(kSide, 0u, kPeak, kHigh);
    const TerrainSteepness steepness = SteepnessOf(*place.heightmap);
    REQUIRE(steepness.size() == place.heightmap->bounds.size());

    // Down from the spike to its neighbours along both sides at once.
    const double rise = static_cast<double>(kHigh) / static_cast<double>(Geometry::kHeightmapMaxHeight) *
                        static_cast<double>(kRange) / kSpacing;
    const float steepest = static_cast<float>(rise * std::sqrt(2.0));
    for (uint32_t level = 0; level < steepness.size(); ++level)
    {
        const int32_t side = static_cast<int32_t>(kPatchQuads << level);
        for (int32_t z = 0; z + side < static_cast<int32_t>(kSide); z += side)
        {
            for (int32_t x = 0; x + side < static_cast<int32_t>(kSide); x += side)
            {
                const float found =
                    SteepestIn(place, steepness, TerrainNode{.corner = glm::ivec2(x, z), .level = level});
                const int32_t peak = static_cast<int32_t>(kPeak);
                const bool under = x <= peak && peak < x + side && z <= peak && peak < z + side;
                CHECK(found == doctest::Approx(under ? steepest : 0.0f));
            }
        }
    }
}
