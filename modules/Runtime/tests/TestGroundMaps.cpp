/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestGroundMaps.cpp
/// @brief Each Terrain's materials are worked out once, again when something
/// they depend on changes and not otherwise, while the last ones still show;
/// and a level waits for them.

#include <doctest/doctest.h>

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/AssetStore.hpp>
#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/ECS/Terrain.hpp>
#include <Assisi/Geometry/GroundMask.hpp>
#include <Assisi/Geometry/GroundRules.hpp>
#include <Assisi/Geometry/Heightmap.hpp>
#include <Assisi/Runtime/GroundMaps.hpp>
#include <Assisi/Runtime/TerrainGather.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <vector>

using namespace Assisi;
using ECS::Terrain;
using ECS::TerrainArea;
using ECS::TerrainPaint;
using Runtime::GroundCover;
using Runtime::GroundMaps;

namespace
{

constexpr uint32_t kSize = 33u;
constexpr uint32_t kWorkers = 2u;
constexpr uint32_t kMaskSize = 16u;
/// More frames than an unused map is kept.
constexpr uint32_t kManyFrames = 1000u;

const Core::AssetId kHeights = Core::DerivedAssetId("heightmaps/level.png");
const Core::AssetId kAreas = Core::DerivedAssetId("masks/areas.png");
const Core::AssetId kPath = Core::DerivedAssetId("masks/path.png");
const Core::AssetId kGrass = Core::DerivedAssetId("materials/grass.amat");
const Core::AssetId kRock = Core::DerivedAssetId("materials/rock.amat");
const Core::AssetId kSand = Core::DerivedAssetId("materials/sand.amat");

using Materials = std::vector<Core::AssetId>;

std::shared_ptr<const Geometry::Heightmap> Level()
{
    std::expected<Geometry::Heightmap, Core::AssetError> heightmap =
        Geometry::MakeHeightmap(std::vector<uint16_t>(static_cast<size_t>(kSize) * kSize, uint16_t{0u}), kSize);
    REQUIRE(heightmap.has_value());
    return std::make_shared<const Geometry::Heightmap>(*std::move(heightmap));
}

std::shared_ptr<const Geometry::GroundMask> Mask(uint8_t grey)
{
    return std::make_shared<const Geometry::GroundMask>(Geometry::GroundMask{
        .greys = std::vector<uint8_t>(static_cast<size_t>(kMaskSize) * kMaskSize, grey), .size = kMaskSize});
}

/// One Terrain in a level, and the maps kept for it.
struct Fixture
{
    ECS::Scene scene;
    Core::AssetStore store;
    GroundMaps maps;
    std::shared_ptr<const Geometry::Heightmap> heightmap = Level();
    ECS::Entity entity;
    Terrain terrain{.heightmap = kHeights, .material = kGrass, .steepMaterial = kRock, .width = 64.f};

    Fixture() : entity(scene.Create()) {}

    const GroundCover &Cover()
    {
        return maps.CoverOf(
            GroundMaps::Ground{.scene = scene, .entity = entity, .terrain = terrain, .heightmap = heightmap}, store);
    }
};

/// The material in the middle of @p cover.
Core::AssetId Middle(const GroundCover &cover)
{
    REQUIRE(cover.map != nullptr);
    return cover.materials.at(cover.map->At(cover.map->size / 2u, cover.map->size / 2u).first);
}

} // namespace

TEST_CASE("Ground of one material needs no map")
{
    Fixture fixture;
    fixture.terrain.steepMaterial = {};
    CHECK(fixture.Cover().settled);
    CHECK(fixture.Cover().map == nullptr);
    CHECK(fixture.Cover().materials == Materials{kGrass});
}

TEST_CASE("A map is made once, and again only when what it is made from changes")
{
    Fixture fixture;
    const std::shared_ptr<const Geometry::GroundMap> first = fixture.Cover().map;
    REQUIRE(first != nullptr);
    CHECK(fixture.Cover().map == first);

    // Not for what only the drawing reads.
    fixture.terrain.textureSize = 9.f;
    CHECK(fixture.Cover().map == first);

    fixture.terrain.width = 640.f;
    const std::shared_ptr<const Geometry::GroundMap> wider = fixture.Cover().map;
    CHECK(wider != first);
    fixture.terrain.materialSpacing = 5.f;
    const std::shared_ptr<const Geometry::GroundMap> coarser = fixture.Cover().map;
    CHECK(coarser->size < wider->size);
    // A heightmap that was saved again is another one under the same name.
    fixture.heightmap = Level();
    CHECK(fixture.Cover().map != coarser);
}

TEST_CASE("Another material in the same place shows at once, on the same map")
{
    Fixture fixture;
    const std::shared_ptr<const Geometry::GroundMap> map = fixture.Cover().map;
    fixture.terrain.material = kSand;
    CHECK(fixture.Cover().map == map);
    CHECK(fixture.Cover().materials == Materials{kSand, kRock});
    CHECK(Middle(fixture.Cover()) == kSand);
}

TEST_CASE("Areas and paint come from their masks, and again when a mask is saved")
{
    Fixture fixture;
    fixture.store.Provide<Geometry::GroundMask>(kAreas, Mask(7u));
    fixture.store.Provide<Geometry::GroundMask>(kPath, Mask(0u));
    fixture.terrain.areaMap = kAreas;
    fixture.terrain.areas = {TerrainArea{.flatMaterial = kSand, .grey = 7u}};
    CHECK(Middle(fixture.Cover()) == kSand);
    fixture.terrain.paint = {TerrainPaint{.mask = kPath, .material = kRock}};
    CHECK(Middle(fixture.Cover()) == kSand);
    fixture.store.Provide<Geometry::GroundMask>(kPath, Mask(255u));
    CHECK(Middle(fixture.Cover()) == kRock);
    fixture.store.Provide<Geometry::GroundMask>(kPath, Mask(0u));
    fixture.store.Provide<Geometry::GroundMask>(kAreas, Mask(8u));
    CHECK(Middle(fixture.Cover()) == kGrass);
}

TEST_CASE("Workers make the next map while the last one shows, and it ends as the latest change asks")
{
    Fixture fixture;
    Core::JobSystem jobs(kWorkers);
    fixture.maps.Initialize(&jobs);
    CHECK_FALSE(fixture.Cover().settled);
    CHECK_FALSE(fixture.Cover().materials.empty());
    jobs.HelpUntil([&fixture] { return fixture.Cover().settled; });
    const std::shared_ptr<const Geometry::GroundMap> first = fixture.Cover().map;
    REQUIRE(first != nullptr);

    // Changed twice before the first of them can be done.
    fixture.terrain.width = 640.f;
    const GroundCover during = fixture.Cover();
    CHECK_FALSE(during.settled);
    CHECK(during.map == first);
    fixture.terrain.width = 320.f;
    CHECK_FALSE(fixture.Cover().settled);
    jobs.HelpUntil([&fixture] { return fixture.Cover().settled; });
    CHECK(fixture.Cover().map->size == Geometry::GroundMapSizeFor(320.f, fixture.terrain.materialSpacing));
}

TEST_CASE("A Terrain that is gone has its map forgotten, and one in use does not")
{
    Fixture fixture;
    const std::shared_ptr<const Geometry::GroundMap> map = fixture.Cover().map;
    for (uint32_t frame = 0; frame < kManyFrames; ++frame)
    {
        fixture.maps.DropUnused();
        (void)fixture.Cover();
    }
    CHECK(fixture.maps.Count() == 1u);
    CHECK(fixture.Cover().map == map);
    for (uint32_t frame = 0; frame < kManyFrames; ++frame)
    {
        fixture.maps.DropUnused();
    }
    CHECK(fixture.maps.Count() == 0u);
}

TEST_CASE("A level waits for its ground's materials to be worked out")
{
    Fixture fixture;
    Core::JobSystem jobs(kWorkers);
    fixture.maps.Initialize(&jobs);
    fixture.store.Provide<Geometry::Heightmap>(kHeights, fixture.heightmap);
    REQUIRE(fixture.scene.Add(fixture.entity, fixture.terrain) != nullptr);
    const Runtime::TerrainAssets assets{.heightmaps = &fixture.store, .groundMaps = &fixture.maps};
    CHECK(Runtime::TerrainsLoading(fixture.scene, assets));
    jobs.HelpUntil([&] { return !Runtime::TerrainsLoading(fixture.scene, assets); });
    CHECK(fixture.Cover().map != nullptr);
}
