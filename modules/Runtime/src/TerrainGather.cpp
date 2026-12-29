/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Runtime/TerrainGather.hpp>

#include <Assisi/Core/AssetStore.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/ECS/Terrain.hpp>
#include <Assisi/ECS/WorldMatrix.hpp>
#include <Assisi/Geometry/Heightmap.hpp>
#include <Assisi/Render/AssetCache.hpp>
#include <Assisi/Render/GroundCache.hpp>
#include <Assisi/Runtime/GroundMaps.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <utility>

namespace Assisi::Runtime
{
namespace
{

Render::TerrainPlace PlaceOf(const ECS::Terrain &terrain, glm::dvec3 centre,
                             std::shared_ptr<const Geometry::Heightmap> heightmap)
{
    const ECS::TerrainExtent extent = ECS::ExtentOf(terrain);
    const double width = static_cast<double>(extent.width);
    Render::TerrainPlace place;
    place.corner = centre + glm::dvec3(-0.5 * width, static_cast<double>(extent.lowest), -0.5 * width);
    place.spacing = width / static_cast<double>(heightmap->size - 1u);
    place.heightRange = extent.height;
    place.heightmap = std::move(heightmap);
    return place;
}

/// Folds @p value's bytes into @p version.
template <typename T> uint64_t Folded(uint64_t version, const T &value)
{
    constexpr uint64_t kSpread = 0x9E3779B97F4A7C15u;
    constexpr uint64_t kLeft = 6u;
    constexpr uint64_t kRight = 2u;
    static_assert(std::is_trivially_copyable_v<T>);
    const std::string_view bytes(reinterpret_cast<const char *>(&value), sizeof(T));
    const uint64_t hash = std::hash<std::string_view>{}(bytes);
    return version ^ (hash + kSpread + (version << kLeft) + (version >> kRight));
}

/// Gives @p body its map, and @p frame the rows of its materials.
void AddCover(const GroundMaps::Ground &ground, const TerrainAssets &assets, Render::TerrainBody &body,
              Render::TerrainFrame &frame)
{
    const GroundCover plain{.map = nullptr, .materials = {ground.terrain.material}, .settled = true};
    const GroundCover &cover =
        assets.groundMaps != nullptr ? assets.groundMaps->CoverOf(ground, *assets.heightmaps) : plain;
    body.groundMap = cover.map;
    body.firstMaterial = static_cast<uint32_t>(frame.materialRows.size());
    body.plainMaterials = assets.materials != nullptr;
    for (const Core::AssetId &id : cover.materials)
    {
        if (assets.materials == nullptr)
        {
            frame.materialRows.push_back(0u);
            continue;
        }
        const Render::Material &material = *assets.materials->ResolveMaterial(id);
        frame.materialRows.push_back(material.Id());
        body.materialsVersion = Folded(Folded(body.materialsVersion, material.Id()), material.Constants());
        const float antiAliasing = Render::SpecularAntiAliasingOf(material.Constants());
        if (id == cover.materials.front())
        {
            body.specularAntiAliasing = antiAliasing;
        }
        body.plainMaterials =
            body.plainMaterials && Render::IsKeepable(material.Constants()) &&
            antiAliasing == body.specularAntiAliasing;
    }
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
    for (auto [entity, world, terrain] : scene.Query<ECS::WorldMatrix, ECS::Terrain>())
    {
        std::shared_ptr<const Geometry::Heightmap> heightmap =
            assets.heightmaps->Resolve<Geometry::Heightmap>(terrain.heightmap);
        if (heightmap == nullptr)
        {
            continue;
        }
        Render::TerrainBody body{.place = PlaceOf(terrain, ECS::WorldPositionOf(world), std::move(heightmap)),
                                 .textureSize = ECS::SafeTerrainLength(terrain.textureSize)};
        AddCover(GroundMaps::Ground{.scene = scene, .entity = entity, .terrain = terrain, .heightmap = body.place.heightmap},
                 assets, body, frame);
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

bool TerrainsLoading(const ECS::Scene &scene, const TerrainAssets &assets)
{
    if (assets.heightmaps == nullptr)
    {
        return false;
    }
    bool missing = false;
    bool unsettled = false;
    for (auto [entity, terrain] : scene.Query<ECS::Terrain>())
    {
        std::shared_ptr<const Geometry::Heightmap> heightmap =
            assets.heightmaps->Resolve<Geometry::Heightmap>(terrain.heightmap);
        if (heightmap == nullptr)
        {
            missing = !terrain.heightmap.IsNil() || missing;
        }
        else if (assets.groundMaps != nullptr)
        {
            const GroundMaps::Ground ground{
                .scene = scene, .entity = entity, .terrain = terrain, .heightmap = std::move(heightmap)};
            unsettled = !assets.groundMaps->CoverOf(ground, *assets.heightmaps).settled || unsettled;
        }
    }
    // One that failed stays missing for good, with nothing left in flight.
    return unsettled || (missing && assets.heightmaps->HasPendingLoads());
}

} // namespace Assisi::Runtime
