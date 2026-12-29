/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Runtime/TerrainGather.hpp>

#include <Assisi/Core/AssetStore.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/ECS/WorldMatrix.hpp>
#include <Assisi/Geometry/Heightmap.hpp>
#include <Assisi/Render/AssetCache.hpp>
#include <Assisi/Runtime/TerrainComponents.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace Assisi::Runtime
{
namespace
{

/// @p length, or the shortest allowed when it is shorter or not a number.
float SafeLength(float length)
{
    return std::isfinite(length) ? std::max(length, kMinTerrainLength) : kMinTerrainLength;
}

float SafeHeight(float height)
{
    return std::isfinite(height) ? height : 0.f;
}

Render::TerrainPlace PlaceOf(const Terrain &terrain, glm::dvec3 centre,
                             std::shared_ptr<const Geometry::Heightmap> heightmap)
{
    const double width = static_cast<double>(SafeLength(terrain.width));
    const float lowest = SafeHeight(terrain.lowest);
    Render::TerrainPlace place;
    place.corner = centre + glm::dvec3(-0.5 * width, static_cast<double>(lowest), -0.5 * width);
    place.spacing = width / static_cast<double>(heightmap->size - 1u);
    place.heightRange = std::max(SafeHeight(terrain.highest) - lowest, 0.f);
    place.heightmap = std::move(heightmap);
    return place;
}

} // namespace

void GatherTerrain(const ECS::Scene &scene, const TerrainAssets &assets, const TerrainGatherView &view,
                   Render::TerrainFrame &frame)
{
    frame.Clear();
    frame.camera = view.camera;
    frame.rangeScale = Render::TerrainRangeScale(view.fovDegrees);
    if (assets.heightmaps == nullptr)
    {
        return;
    }
    for (auto [entity, world, terrain] : scene.Query<ECS::WorldMatrix, Terrain>())
    {
        std::shared_ptr<const Geometry::Heightmap> heightmap =
            assets.heightmaps->Resolve<Geometry::Heightmap>(terrain.heightmap);
        if (heightmap == nullptr)
        {
            continue;
        }
        Render::TerrainBody body{.place = PlaceOf(terrain, ECS::WorldPositionOf(world), std::move(heightmap)),
                                 .textureSize = SafeLength(terrain.textureSize)};
        if (assets.materials != nullptr)
        {
            body.materialRow = assets.materials->ResolveMaterial(terrain.material)->Id();
        }
        body.firstNode = static_cast<uint32_t>(frame.nodes.size());
        Render::SelectTerrainNodes(body.place,
                                   Render::TerrainGridView{.camera = view.camera,
                                                           .frustumOrigin = view.camera,
                                                           .frustum = view.frustum,
                                                           .drawDistance = view.drawDistance,
                                                           .rangeScale = frame.rangeScale},
                                   static_cast<uint32_t>(frame.bodies.size()), frame.nodes);
        body.nodeCount = static_cast<uint32_t>(frame.nodes.size()) - body.firstNode;
        frame.bodies.push_back(std::move(body));
    }
}

bool TerrainsLoading(const ECS::Scene &scene, Core::AssetStore *heightmaps)
{
    if (heightmaps == nullptr)
    {
        return false;
    }
    bool missing = false;
    for (auto [entity, terrain] : scene.Query<Terrain>())
    {
        const bool named = !terrain.heightmap.IsNil();
        missing = (named && heightmaps->Resolve<Geometry::Heightmap>(terrain.heightmap) == nullptr) || missing;
    }
    // One that failed stays missing for good, with nothing left in flight.
    return missing && heightmaps->HasPendingLoads();
}

} // namespace Assisi::Runtime
