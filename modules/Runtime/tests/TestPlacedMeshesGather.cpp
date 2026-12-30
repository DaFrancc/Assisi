/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestPlacedMeshesGather.cpp
/// @brief A level waits for a placement list that is loading but not for one
/// that is not there, and copies draw at the level the settings name.

#include <doctest/doctest.h>

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/AssetProvider.hpp>
#include <Assisi/Core/AssetStore.hpp>
#include <Assisi/Core/BitStream.hpp>
#include <Assisi/Core/CookedBlob.hpp>
#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/ECS/Hierarchy.hpp>
#include <Assisi/ECS/PlacedMeshes.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/ECS/Transform.hpp>
#include <Assisi/Geometry/PlacementList.hpp>
#include <Assisi/Render/AssetCache.hpp>
#include <Assisi/Render/PlacedMeshes.hpp>
#include <Assisi/Runtime/LodSelection.hpp>
#include <Assisi/Runtime/PlacedMeshesGather.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

using namespace Assisi;
using Assisi::ECS::PlacedMeshes;
using Assisi::ECS::Transform;

namespace
{

constexpr std::uint32_t kWorkers = 1;

const Core::AssetId kForest = Core::DerivedAssetId("placements/forest.aplc");
const Core::AssetId kMissing = Core::DerivedAssetId("placements/absent.aplc");

/// A stone and then a tree.
Geometry::PlacementList Forest()
{
    std::vector<Geometry::Placement> placements(2u);
    placements[1].kind = 1u;
    return Geometry::MakePlacementList({"stone", "tree"}, std::move(placements)).value();
}

/// A package holding kForest and nothing else.
class OneList final : public Core::AssetProvider
{
public:
    [[nodiscard]] std::expected<std::vector<std::byte>, Core::AssetError> Open(Core::AssetId id) const override
    {
        if (id != kForest)
        {
            return std::unexpected(Core::AssetErrorCode::UnknownAssetId);
        }
        Core::BitWriter writer;
        Core::WriteCookedHeader(writer, Geometry::kPlacementListKind);
        writer.WriteBytes(Geometry::WritePlacementList(Forest()));
        const std::span<const std::byte> blob = writer.Data();
        return std::vector<std::byte>(blob.begin(), blob.end());
    }

    [[nodiscard]] std::expected<Core::AssetId, Core::AssetError> Resolve(std::string_view) const override
    {
        return std::unexpected(Core::AssetErrorCode::UnknownAssetId);
    }
};

void Place(ECS::Scene &scene, const PlacedMeshes &placed, const glm::dvec3 &position = glm::dvec3(0.0))
{
    const ECS::Entity entity = scene.Create();
    REQUIRE(scene.Add(entity, Transform{.position = position}) != nullptr);
    REQUIRE(scene.Add(entity, placed) != nullptr);
}

} // namespace

TEST_CASE("A level waits for its placement list, and then has one body of it")
{
    Core::JobSystem jobs(kWorkers);
    const OneList package;
    Core::AssetStore store;
    store.Initialize(jobs, package);
    Render::AssetCache models;
    const Runtime::PlacedAssets assets{.lists = &store, .models = &models};
    ECS::Scene scene;
    PlacedMeshes placed{.list = kForest, .hidden = {1u}};
    // The other way round from the list, with one it does not have.
    placed.models.push_back(ECS::PlacedModel{.kind = Core::InternedString("tree"), .castsShadows = false});
    placed.models.push_back(ECS::PlacedModel{.kind = Core::InternedString("fence")});
    Place(scene, placed, glm::dvec3(7.0, 0.0, -3.0));
    (void)ECS::PropagateTransforms(scene, 0u);

    std::vector<Render::PlacedBody> bodies;
    CHECK(Runtime::PlacedMeshesLoading(scene, assets));
    Runtime::GatherPlacedMeshes(scene, assets, bodies);
    CHECK(bodies.empty());
    jobs.HelpUntil([&store] { return !store.HasPendingLoads(); }, true);
    CHECK_FALSE(Runtime::PlacedMeshesLoading(scene, assets));

    Runtime::GatherPlacedMeshes(scene, assets, bodies);
    REQUIRE(bodies.size() == 1u);
    CHECK(bodies[0].origin == glm::dvec3(7.0, 0.0, -3.0));
    CHECK(bodies[0].hidden.size() == 1u);
    // One for each of the list's kinds, in the list's order.
    REQUIRE(bodies[0].models.size() == 2u);
    CHECK(bodies[0].models[0].castsShadows);
    CHECK_FALSE(bodies[0].models[1].castsShadows);
}

TEST_CASE("A level does not wait for a placement list that is not there")
{
    Core::JobSystem jobs(kWorkers);
    const OneList package;
    Core::AssetStore store;
    store.Initialize(jobs, package);
    ECS::Scene scene;
    Place(scene, PlacedMeshes{.list = kMissing});
    Place(scene, PlacedMeshes{});

    CHECK(Runtime::PlacedMeshesLoading(scene, {.lists = &store}));
    jobs.HelpUntil([&store] { return !store.HasPendingLoads(); }, true);
    CHECK_FALSE(Runtime::PlacedMeshesLoading(scene, {.lists = &store}));
    CHECK_FALSE(Runtime::PlacedMeshesLoading(scene, {}));
}

TEST_CASE("Copies draw at the level the settings name, or each at its own")
{
    Runtime::LodSettings settings;
    const auto levelUnder = [&settings]
    { return Runtime::PlacedDetailFor(settings, glm::dvec3(0.0), 1.f).namedLevel; };
    CHECK(levelUnder() == Render::kMeasurePlacedLevel);
    settings.forcedLevel = 2;
    CHECK(levelUnder() == 2u);
    settings.enabled = false;
    CHECK(levelUnder() == 0u);
}
