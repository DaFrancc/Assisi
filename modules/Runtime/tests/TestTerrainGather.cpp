/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestTerrainGather.cpp
/// @brief The scene's Terrains become the frame's ground: centred on their
/// entities, as wide and high as authored, listed even out of view because they
/// still cast shadows; and a level waits for a heightmap that is loading but
/// not for one that is not there.

#include <doctest/doctest.h>

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Core/AssetProvider.hpp>
#include <Assisi/Core/AssetStore.hpp>
#include <Assisi/Core/BitStream.hpp>
#include <Assisi/Core/CookedBlob.hpp>
#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/ECS/Hierarchy.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/ECS/Terrain.hpp>
#include <Assisi/ECS/Transform.hpp>
#include <Assisi/Geometry/Heightmap.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Frustum.hpp>
#include <Assisi/Render/TerrainGrid.hpp>
#include <Assisi/Runtime/TerrainGather.hpp>

#include <cmath>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

using namespace Assisi;
using Assisi::ECS::Terrain;
using Assisi::ECS::Transform;

namespace
{

constexpr uint32_t kSize = 65u;
constexpr std::uint32_t kWorkers = 1;

const Core::AssetId kHeights = Core::DerivedAssetId("heightmaps/hill.png");
const Core::AssetId kMissing = Core::DerivedAssetId("heightmaps/absent.png");

Geometry::Heightmap Level()
{
    std::expected<Geometry::Heightmap, Core::AssetError> heightmap =
        Geometry::MakeHeightmap(std::vector<uint16_t>(static_cast<size_t>(kSize) * kSize, uint16_t{0u}), kSize);
    REQUIRE(heightmap.has_value());
    return *std::move(heightmap);
}

/// A package holding kHeights and nothing else.
class OneHeightmap final : public Core::AssetProvider
{
public:
    [[nodiscard]] std::expected<std::vector<std::byte>, Core::AssetError> Open(Core::AssetId id) const override
    {
        if (id != kHeights)
        {
            return std::unexpected(Core::AssetErrorCode::UnknownAssetId);
        }
        Core::BitWriter writer;
        Core::WriteCookedHeader(writer, Geometry::kHeightmapKind);
        writer.WriteBytes(Geometry::WriteHeightmap(Level()));
        const std::span<const std::byte> blob = writer.Data();
        return std::vector<std::byte>(blob.begin(), blob.end());
    }

    [[nodiscard]] std::expected<Core::AssetId, Core::AssetError> Resolve(std::string_view) const override
    {
        return std::unexpected(Core::AssetErrorCode::UnknownAssetId);
    }
};

void Place(ECS::Scene &scene, const Transform &transform, const Terrain &terrain)
{
    const ECS::Entity entity = scene.Create();
    REQUIRE(scene.Add(entity, transform) != nullptr);
    REQUIRE(scene.Add(entity, terrain) != nullptr);
}

/// A store that already holds kHeights.
struct Provided
{
    Core::AssetStore store;
    Provided() { store.Provide<Geometry::Heightmap>(kHeights, std::make_shared<const Geometry::Heightmap>(Level())); }
};

Render::TerrainFrame Gather(ECS::Scene &scene, Core::AssetStore *store, const Runtime::TerrainGatherView &view)
{
    (void)ECS::PropagateTransforms(scene, 0u);
    Render::TerrainFrame frame;
    Runtime::GatherTerrain(scene, Runtime::TerrainAssets{.heightmaps = store}, view, frame);
    return frame;
}

} // namespace

TEST_CASE("A Terrain is centred on its entity, as wide and as high as it says")
{
    ECS::Scene scene;
    // Turned and scaled, which ground ignores.
    Place(scene,
          Transform{.position = glm::dvec3(100.0, 5.0, -50.0),
                    .rotation = glm::angleAxis(1.0f, glm::vec3(0.0f, 1.0f, 0.0f)),
                    .scale = glm::vec3(3.0f)},
          Terrain{.heightmap = kHeights, .width = 640.0f, .lowest = -10.0f, .highest = 90.0f, .textureSize = 8.0f});
    Provided assets;
    const Render::TerrainFrame frame =
        Gather(scene, &assets.store, {.camera = glm::dvec3(100.0, 20.0, -50.0), .drawDistance = 5000.0f});
    REQUIRE(frame.bodies.size() == 1u);
    const Render::TerrainBody &body = frame.bodies.front();
    CHECK(body.place.corner == glm::dvec3(-220.0, -5.0, -370.0));
    CHECK(body.place.spacing == doctest::Approx(10.0));
    CHECK(body.place.heightRange == doctest::Approx(100.0f));
    CHECK(body.textureSize == doctest::Approx(8.0f));
    CHECK(body.nodeCount == frame.nodes.size());
    CHECK(body.nodeCount > 0u);
}

TEST_CASE("Several Terrains share a frame's patches, each its own run of them")
{
    ECS::Scene scene;
    Place(scene, Transform{}, Terrain{.heightmap = kHeights, .width = 640.0f});
    Place(scene, Transform{.position = glm::dvec3(640.0, 0.0, 0.0)}, Terrain{.heightmap = kHeights, .width = 640.0f});
    Provided assets;
    const Render::TerrainFrame frame =
        Gather(scene, &assets.store, {.camera = glm::dvec3(300.0, 20.0, 0.0), .drawDistance = 5000.0f});
    REQUIRE(frame.bodies.size() == 2u);
    CHECK(frame.bodies[0].firstNode == 0u);
    CHECK(frame.bodies[1].firstNode == frame.bodies[0].nodeCount);
    for (uint32_t index = 0; index < frame.nodes.size(); ++index)
    {
        CHECK(frame.nodes[index].terrain == (index < frame.bodies[1].firstNode ? 0u : 1u));
    }
}

TEST_CASE("Ground behind the camera draws no patch and is still listed, for its shadow")
{
    ECS::Scene scene;
    Place(scene, Transform{.position = glm::dvec3(0.0, 0.0, 500.0)}, Terrain{.heightmap = kHeights, .width = 100.0f});
    Provided assets;
    const Render::Frustum frustum =
        Render::Frustum::FromViewProjection(glm::perspective(glm::radians(60.0f), 1.5f, 0.1f, 1000.0f));
    const Render::TerrainFrame frame =
        Gather(scene, &assets.store, {.camera = glm::dvec3(0.0), .frustum = &frustum, .drawDistance = 1000.0f});
    REQUIRE(frame.bodies.size() == 1u);
    CHECK(frame.bodies.front().nodeCount == 0u);
    CHECK(frame.nodes.empty());
}

TEST_CASE("Values no ground can have are made ones it can")
{
    ECS::Scene scene;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    Place(scene, Transform{},
          Terrain{.heightmap = kHeights, .width = -5.0f, .lowest = nan, .highest = -3.0f, .textureSize = 0.0f});
    Provided assets;
    const Render::TerrainFrame frame = Gather(scene, &assets.store, {.drawDistance = 1000.0f});
    REQUIRE(frame.bodies.size() == 1u);
    const Render::TerrainBody &body = frame.bodies.front();
    CHECK(body.place.spacing > 0.0);
    CHECK(body.place.heightRange == 0.0f);
    CHECK(body.place.corner.y == 0.0);
    CHECK(body.textureSize > 0.0f);
}

TEST_CASE("A level waits for its heightmap to load, and draws no ground until it has")
{
    Core::JobSystem jobs(kWorkers);
    const OneHeightmap package;
    Core::AssetStore store;
    store.Initialize(jobs, package);
    ECS::Scene scene;
    Place(scene, Transform{}, Terrain{.heightmap = kHeights});

    CHECK(Runtime::TerrainsLoading(scene, {.heightmaps = &store}));
    CHECK(Gather(scene, &store, {.drawDistance = 1000.0f}).bodies.empty());
    jobs.HelpUntil([&store] { return !store.HasPendingLoads(); }, true);
    CHECK_FALSE(Runtime::TerrainsLoading(scene, {.heightmaps = &store}));
    CHECK(Gather(scene, &store, {.drawDistance = 1000.0f}).bodies.size() == 1u);
}

TEST_CASE("A level does not wait for a heightmap that is not there")
{
    Core::JobSystem jobs(kWorkers);
    const OneHeightmap package;
    Core::AssetStore store;
    store.Initialize(jobs, package);
    ECS::Scene scene;
    Place(scene, Transform{}, Terrain{.heightmap = kMissing});
    Place(scene, Transform{}, Terrain{});

    CHECK(Runtime::TerrainsLoading(scene, {.heightmaps = &store}));
    jobs.HelpUntil([&store] { return !store.HasPendingLoads(); }, true);
    CHECK_FALSE(Runtime::TerrainsLoading(scene, {.heightmaps = &store}));
    CHECK_FALSE(Runtime::TerrainsLoading(scene, {}));
}
