/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/TerrainGrid.hpp>

#include <Assisi/Geometry/Bounds.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace Assisi::Render
{
namespace
{

static_assert(Geometry::kHeightmapBlockQuads == kPatchQuads, "A patch must cover a whole block of known bounds.");

/// Whether any of the ground in @p square is in the view's frustum.
bool InFrustum(const TerrainPlace &place, const TerrainGridView &view, const PatchSquare &square)
{
    if (view.frustum == nullptr)
    {
        return true;
    }
    const uint32_t side = kPatchQuads << square.level;
    const Geometry::HeightBounds bounds = place.heightmap->BoundsOf(
        square.level, static_cast<uint32_t>(square.corner.x) / side, static_cast<uint32_t>(square.corner.y) / side);
    const double metresPerHeight =
        static_cast<double>(place.heightRange) / static_cast<double>(Geometry::kHeightmapMaxHeight);
    const glm::dvec3 origin = place.corner - view.frustumOrigin;
    const glm::dvec3 low =
        origin + glm::dvec3(square.corner.x * place.spacing, static_cast<double>(bounds.low) * metresPerHeight,
                            square.corner.y * place.spacing);
    const glm::dvec3 high = origin + glm::dvec3((square.corner.x + square.side) * place.spacing,
                                                static_cast<double>(bounds.high) * metresPerHeight,
                                                (square.corner.y + square.side) * place.spacing);
    return view.frustum->IntersectsAabb(Geometry::Aabb{.min = glm::vec3(low), .max = glm::vec3(high)});
}

} // namespace

float TerrainRangeScale(float fovDegrees)
{
    const float reference = std::tan(glm::radians(kTerrainReferenceFovDegrees) * 0.5f);
    const float zoom = reference / std::tan(glm::radians(fovDegrees) * 0.5f);
    // A view wider than the reference keeps its range: a shorter one would
    // break the bound kPatchRangeScale keeps.
    return kPatchRangeScale * std::clamp(zoom, 1.0f, kMaxTerrainZoom);
}

double HeightAboveTerrain(const TerrainPlace &place, glm::dvec3 camera)
{
    return std::max(camera.y - (place.corner.y + static_cast<double>(place.heightRange)), 0.0);
}

void SelectTerrainNodes(const TerrainPlace &place, const TerrainGridView &view, uint32_t terrain,
                        std::vector<TerrainNode> &nodes)
{
    if (place.heightmap == nullptr || !(place.spacing > 0.0))
    {
        return;
    }
    // Walked in quads, so every corner is a whole number.
    const uint32_t quads = place.heightmap->size - 1u;
    const glm::dvec3 camera = view.camera - place.corner;
    const PatchWalk walk{.camera = glm::dvec2(camera.x, camera.z) / place.spacing,
                         .height = HeightAboveTerrain(place, view.camera) / place.spacing,
                         .drawDistance = static_cast<double>(view.drawDistance) / place.spacing,
                         .rangeScale = static_cast<double>(view.rangeScale)};
    const uint32_t top = static_cast<uint32_t>(std::countr_zero(quads / kPatchQuads));
    WalkPatches(
        walk, PatchSquare{.side = static_cast<double>(quads), .level = top},
        [&](const PatchSquare &square) { return InFrustum(place, view, square); },
        [&](const PatchSquare &square)
        {
            nodes.push_back(
                TerrainNode{.corner = glm::ivec2(square.corner), .level = square.level, .terrain = terrain});
        });
}

TerrainSteepness SteepnessOf(const Geometry::Heightmap &heightmap)
{
    const uint32_t last = heightmap.size - 1u;
    uint32_t across = last / Geometry::kHeightmapBlockQuads;
    TerrainSteepness steepness;
    std::vector<float> finest(static_cast<std::size_t>(across) * across, 0.0f);
    for (uint32_t z = 0; z < last; ++z)
    {
        for (uint32_t x = 0; x < last; ++x)
        {
            const float here = static_cast<float>(heightmap.At(x, z));
            const float east = static_cast<float>(heightmap.At(x + 1u, z)) - here;
            const float south = static_cast<float>(heightmap.At(x, z + 1u)) - here;
            float &block = finest[static_cast<std::size_t>(z / Geometry::kHeightmapBlockQuads) * across +
                                  x / Geometry::kHeightmapBlockQuads];
            block = std::max(block, east * east + south * south);
        }
    }
    for (float &block : finest)
    {
        block = std::sqrt(block);
    }
    steepness.push_back(std::move(finest));
    while (across > 1u)
    {
        const std::vector<float> &finer = steepness.back();
        const uint32_t half = across / 2u;
        std::vector<float> coarser(static_cast<std::size_t>(half) * half, 0.0f);
        for (std::size_t index = 0; index < finer.size(); ++index)
        {
            const std::size_t x = index % across / 2u;
            const std::size_t z = index / across / 2u;
            coarser[z * half + x] = std::max(coarser[z * half + x], finer[index]);
        }
        steepness.push_back(std::move(coarser));
        across = half;
    }
    return steepness;
}

float SteepestIn(const TerrainPlace &place, const TerrainSteepness &steepness, const TerrainNode &node)
{
    const uint32_t side = Geometry::kHeightmapBlockQuads << node.level;
    const std::size_t across = (place.heightmap->size - 1u) / side;
    const std::size_t x = static_cast<uint32_t>(node.corner.x) / side;
    const std::size_t z = static_cast<uint32_t>(node.corner.y) / side;
    const double metresPerStep =
        static_cast<double>(place.heightRange) / static_cast<double>(Geometry::kHeightmapMaxHeight);
    return static_cast<float>(static_cast<double>(steepness[node.level][z * across + x]) * metresPerStep /
                              place.spacing);
}

} // namespace Assisi::Render
