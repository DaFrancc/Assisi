/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Runtime/PlacedMeshesGather.hpp>

#include <Assisi/Core/AssetStore.hpp>
#include <Assisi/ECS/PlacedMeshes.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/ECS/WorldMatrix.hpp>
#include <Assisi/Geometry/PlacementList.hpp>
#include <Assisi/Render/AssetCache.hpp>
#include <Assisi/Render/ImpostorMaker.hpp>
#include <Assisi/Render/MeshBuffer.hpp>
#include <Assisi/Render/MeshCuller.hpp>
#include <Assisi/Runtime/LodSelection.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Assisi::Runtime
{
namespace
{

/// @p source as it is drawn: nothing until its mesh has loaded.
Render::PlacedModel ModelOf(const ECS::PlacedModel &source, const PlacedAssets &assets)
{
    Render::AssetCache &cache = *assets.models;
    Render::PlacedModel model{.materials = {},
                              .mesh = cache.ResolveMesh(source.mesh),
                              .impostor = nullptr,
                              .sway = source.sway,
                              .castsShadows = source.options.Has(ECS::PlacedModelOption::CastsShadows)};
    if (model.mesh == nullptr)
    {
        return model;
    }
    std::vector<const Render::Material *> materials;
    const size_t slots = model.mesh->Materials().size();
    for (size_t slot = 0u; slot < slots; ++slot)
    {
        const Core::AssetId material = cache.SlotMaterial(source.mesh, static_cast<uint32_t>(slot));
        materials.push_back(cache.ResolveMaterial(material));
    }
    // A primitive has no slots and draws with the fallback, as an entity's does.
    if (slots == 0u)
    {
        materials.push_back(cache.FallbackMaterial());
    }
    for (const Render::Material *const material : materials)
    {
        model.materials.push_back(Render::CullMaterialFor(material));
    }
    if (assets.impostors != nullptr && source.options.Has(ECS::PlacedModelOption::Impostor))
    {
        model.impostor = assets.impostors->Resolve(cache, *model.mesh, materials);
    }
    return model;
}

} // namespace

Render::PlacedDetail PlacedDetailFor(const LodSettings &settings, const glm::dvec3 &eye, float tanHalfFovY)
{
    Render::PlacedDetail detail{.eye = eye,
                                .tanHalfFovY = tanHalfFovY,
                                .lodBias = settings.bias,
                                .fadeStretch = settings.fade,
                                .namedLevel = Render::kMeasurePlacedLevel,
                                .coarserInShadow = settings.shadowLod};
    if (!settings.enabled)
    {
        detail.namedLevel = 0u;
    }
    else if (settings.forcedLevel >= 0)
    {
        detail.namedLevel = static_cast<uint32_t>(settings.forcedLevel);
    }
    return detail;
}

void GatherPlacedMeshes(const ECS::Scene &scene, const PlacedAssets &assets, std::vector<Render::PlacedBody> &bodies)
{
    bodies.clear();
    if (assets.lists == nullptr || assets.models == nullptr)
    {
        return;
    }
    for (auto [entity, world, placed] : scene.Query<ECS::WorldMatrix, ECS::PlacedMeshes>())
    {
        Render::PlacedBody body{.origin = ECS::WorldPositionOf(world),
                                .list = assets.lists->Resolve<Geometry::PlacementList>(placed.list),
                                .models = {},
                                .hidden = placed.hidden};
        if (body.list == nullptr)
        {
            continue;
        }
        for (const std::string &kind : body.list->kinds)
        {
            const std::vector<ECS::PlacedModel>::const_iterator model =
                std::ranges::find_if(placed.models, [&kind](const ECS::PlacedModel &candidate)
                                     { return candidate.kind.View() == kind; });
            body.models.push_back(model != placed.models.end() ? ModelOf(*model, assets) : Render::PlacedModel{});
        }
        bodies.push_back(std::move(body));
    }
}

bool PlacedMeshesLoading(const ECS::Scene &scene, const PlacedAssets &assets)
{
    if (assets.lists == nullptr)
    {
        return false;
    }
    bool missing = false;
    for (auto [entity, placed] : scene.Query<ECS::PlacedMeshes>())
    {
        const bool absent = assets.lists->Resolve<Geometry::PlacementList>(placed.list) == nullptr;
        missing = (absent && !placed.list.IsNil()) || missing;
    }
    // One that failed stays missing for good, with nothing left in flight.
    return missing && assets.lists->HasPendingLoads();
}

} // namespace Assisi::Runtime
