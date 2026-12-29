/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file TerrainGather.hpp
/// @brief The scene's Terrains, as one frame draws them.

#include <Assisi/ECS/SceneFwd.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Frustum.hpp>
#include <Assisi/Render/TerrainGrid.hpp>

namespace Assisi::Core
{
class AssetStore;
}
namespace Assisi::Render
{
class AssetCache;
}

namespace Assisi::Runtime
{

class GroundMaps;

/// @brief Where a terrain's heightmap and materials come from.
struct TerrainAssets
{
    /// Null finds no heightmap, so nothing is drawn.
    Core::AssetStore *heightmaps = nullptr;
    /// Null draws every terrain with the fallback material.
    Render::AssetCache *materials = nullptr;
    /// Null covers every terrain with its first material.
    GroundMaps *groundMaps = nullptr;
};

/// @brief What the frame is drawn from.
struct TerrainGatherView
{
    glm::dvec3 camera{0.0};
    /// The frustum, measured from the camera; null keeps every patch in range.
    const Render::Frustum *frustum = nullptr;
    /// Nothing further than this is drawn, in metres.
    float drawDistance = 0.0f;
    /// The camera's vertical field of view, in degrees.
    float fovDegrees = Render::kTerrainReferenceFovDegrees;
};

/// @brief Fills @p frame with every Terrain whose heightmap has loaded, and
/// the patches of each that @p view sees. One still loading is asked for and
/// left out.
void GatherTerrain(const ECS::Scene &scene, const TerrainAssets &assets, const TerrainGatherView &view,
                   Render::TerrainFrame &frame);

/// @brief Whether any Terrain in @p scene is waiting for its heightmap, or for
/// its materials to be worked out, starting on each that has not been. A file
/// that failed to load is not waited for, and nothing is without heightmaps.
[[nodiscard]] bool TerrainsLoading(const ECS::Scene &scene, const TerrainAssets &assets);

} // namespace Assisi::Runtime
