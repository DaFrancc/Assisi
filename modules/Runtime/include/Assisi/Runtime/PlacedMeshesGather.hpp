/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file PlacedMeshesGather.hpp
/// @brief The scene's PlacedMeshes, as one frame draws them.

#include <Assisi/ECS/SceneFwd.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/PlacedMeshes.hpp>

#include <vector>

namespace Assisi::Core
{
class AssetStore;
}
namespace Assisi::Render
{
class AssetCache;
class ImpostorMaker;
}

namespace Assisi::Runtime
{

struct LodSettings;

/// @brief Where placement lists, and the models their copies are drawn as, come
/// from. Nothing is drawn while either is null.
struct PlacedAssets
{
    Core::AssetStore *lists = nullptr;
    Render::AssetCache *models = nullptr;
    /// Null draws every copy as its mesh, however far.
    Render::ImpostorMaker *impostors = nullptr;
};

/// @brief How copies' levels are picked under @p settings, for a camera at
/// @p eye. As LodSelector picks an entity's, but with no dead band.
[[nodiscard]] Render::PlacedDetail PlacedDetailFor(const LodSettings &settings, const glm::dvec3 &eye,
                                                   float tanHalfFovY);

/// @brief Fills @p bodies with every PlacedMeshes whose list has loaded. A list,
/// mesh or material still loading is asked for: a list's copies are left out
/// until it arrives, and a mesh's until that does.
void GatherPlacedMeshes(const ECS::Scene &scene, const PlacedAssets &assets, std::vector<Render::PlacedBody> &bodies);

/// @brief Whether any PlacedMeshes in @p scene is waiting for its list, starting
/// on it. One that failed to load is not waited for. The models are the asset
/// cache's to say.
[[nodiscard]] bool PlacedMeshesLoading(const ECS::Scene &scene, const PlacedAssets &assets);

} // namespace Assisi::Runtime
