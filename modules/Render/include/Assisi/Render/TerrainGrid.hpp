/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file TerrainGrid.hpp
/// @brief The patches ground made from a heightmap is drawn with, and
/// everything one frame draws of it.
///
/// PatchGrid's squares over the heightmap's quads: the finest level has a
/// vertex at every height, and each coarser one at every other of the level
/// below. A square's lowest and highest point only decide whether it is in
/// view.

#include <Assisi/Geometry/GroundRules.hpp>
#include <Assisi/Geometry/Heightmap.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Frustum.hpp>
#include <Assisi/Render/PatchGrid.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace Assisi::Render
{

/// @brief The camera's vertical field of view the levels' ranges are set for,
/// in degrees. A narrower view magnifies the ground, so it is drawn as finely
/// as if it were nearer by the same amount.
inline constexpr float kTerrainReferenceFovDegrees = 60.0f;

/// @brief The most a narrow view brings the ground nearer: enough for a
/// twenty-power scope, past which a level's range only grows the patch count.
inline constexpr float kMaxTerrainZoom = 20.0f;

/// @brief A heightmap placed in the world.
struct TerrainPlace
{
    std::shared_ptr<const Geometry::Heightmap> heightmap;
    /// Where the first height, the north-west corner, is; y is where a height
    /// of zero lies.
    glm::dvec3 corner{0.0};
    /// Metres between neighbouring heights.
    double spacing = 1.0;
    /// Metres from the lowest height that can be stored to the highest.
    float heightRange = 0.0f;

    bool operator==(const TerrainPlace &) const = default;
};

/// @brief One patch to draw.
struct TerrainNode
{
    /// The height its north-west vertex is at, counted along the heightmap.
    glm::ivec2 corner{0};
    /// Its vertices are 2 to this power heights apart.
    uint32_t level = 0u;
    /// Which of the frame's terrains it is of.
    uint32_t terrain = 0u;
};

/// @brief What patches are picked for.
struct TerrainGridView
{
    /// What detail is measured from.
    glm::dvec3 camera{0.0};
    /// What the frustum is measured from.
    glm::dvec3 frustumOrigin{0.0};
    /// Null draws every patch in range.
    const Frustum *frustum = nullptr;
    /// Nothing further than this from the camera is drawn, in metres.
    float drawDistance = 0.0f;
    float rangeScale = kPatchRangeScale;
};

/// @brief One terrain, and which of the frame's patches draw it.
struct TerrainBody
{
    TerrainPlace place;
    /// Which of its materials is where, or null when the first covers it all.
    std::shared_ptr<const Geometry::GroundMap> groundMap{};
    /// Changes whenever what its materials look like does.
    uint64_t materialsVersion = 0u;
    /// Metres a material's textures cover before they repeat.
    float textureSize = 1.0f;
    /// Where its materials start in the frame's materialRows.
    uint32_t firstMaterial = 0u;
    uint32_t firstNode = 0u;
    uint32_t nodeCount = 0u;
    /// The most its materials' roughness is widened by to steady their glints.
    float specularAntiAliasing = 0.0f;
    /// Whether nothing about its materials is out of the ordinary, so that the
    /// ground may be kept painted: none glows or tints its shine, and all
    /// steady their glints alike.
    bool plainMaterials = false;
};

/// @brief All the ground one frame draws.
struct TerrainFrame
{
    /// Every terrain whose heightmap has loaded, in view or not: one behind the
    /// camera still casts shadows into view.
    std::vector<TerrainBody> bodies;
    std::vector<TerrainNode> nodes;
    /// The row in the material table of each material of each terrain.
    std::vector<uint32_t> materialRows;
    glm::dvec3 camera{0.0};
    /// The camera's TerrainRangeScale.
    float rangeScale = kPatchRangeScale;

    void Clear()
    {
        bodies.clear();
        nodes.clear();
        materialRows.clear();
    }
};

/// @brief How many of its sides away a level is drawn, seen with a vertical
/// field of view of @p fovDegrees.
[[nodiscard]] float TerrainRangeScale(float fovDegrees);

/// @brief How steep the ground gets within each block of a heightmap, block for
/// block as Geometry::Heightmap::bounds: the most stored steps it rises from one
/// height to the next.
using TerrainSteepness = std::vector<std::vector<float>>;
[[nodiscard]] TerrainSteepness SteepnessOf(const Geometry::Heightmap &heightmap);

/// @brief The most the ground under @p node rises for each metre along it.
/// @pre @p steepness is of @p place's heightmap.
[[nodiscard]] float SteepestIn(const TerrainPlace &place, const TerrainSteepness &steepness, const TerrainNode &node);

/// @brief How far @p camera is above the highest the ground at @p place can
/// reach, in metres; zero anywhere lower.
///
/// The one height detail is measured to. Among or beside the hills it is zero,
/// so ground is drawn at least as finely as its true distance asks for.
[[nodiscard]] double HeightAboveTerrain(const TerrainPlace &place, glm::dvec3 camera);

/// @brief Adds to @p nodes the patches that draw @p place from @p view, as
/// terrain @p terrain.
void SelectTerrainNodes(const TerrainPlace &place, const TerrainGridView &view, uint32_t terrain,
                        std::vector<TerrainNode> &nodes);

} // namespace Assisi::Render
