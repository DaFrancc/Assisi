/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestTerrainRules.cpp
/// @brief A Terrain's picks, and what is changed by hand, become one list of
/// rules: areas not set up take the map's own materials, the harder edge wins
/// where two meet, and a changed number stays while the rest follow the picks.

#include <doctest/doctest.h>

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/ECS/Terrain.hpp>
#include <Assisi/Geometry/GroundRules.hpp>
#include <Assisi/Runtime/TerrainRules.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using namespace Assisi;
using ECS::Terrain;
using ECS::TerrainArea;
using ECS::TerrainBorder;
using ECS::TerrainChange;
using ECS::TerrainEdge;
using ECS::TerrainLayer;
using ECS::TerrainPaint;
using ECS::TerrainValue;
using Geometry::GroundBorder;
using Geometry::GroundRule;
using Runtime::TerrainSetup;

namespace
{

const Core::AssetId kGrass = Core::DerivedAssetId("materials/grass.amat");
const Core::AssetId kRock = Core::DerivedAssetId("materials/rock.amat");
const Core::AssetId kMud = Core::DerivedAssetId("materials/mud.amat");
const Core::AssetId kGravel = Core::DerivedAssetId("materials/gravel.amat");
const Core::AssetId kSnow = Core::DerivedAssetId("materials/snow.amat");
const Core::AssetId kAreas = Core::DerivedAssetId("masks/areas.png");
const Core::AssetId kPath = Core::DerivedAssetId("masks/path.png");

constexpr uint8_t kLake = 2u;
constexpr uint8_t kForest = 5u;

/// The rules for the region grey @p grey names, or for region @p grey when
/// @p region says so.
std::vector<GroundRule> RulesOf(const TerrainSetup &setup, uint16_t region)
{
    std::vector<GroundRule> rules;
    for (const GroundRule &rule : setup.rules.rules)
    {
        if (rule.region == region)
        {
            rules.push_back(rule);
        }
    }
    return rules;
}

std::vector<Core::AssetId> MaterialsOf(const TerrainSetup &setup, uint16_t region)
{
    std::vector<Core::AssetId> materials;
    for (const GroundRule &rule : RulesOf(setup, region))
    {
        materials.push_back(setup.materials.at(rule.material));
    }
    return materials;
}

uint16_t RegionOf(const TerrainSetup &setup, uint8_t grey)
{
    return setup.rules.regionOfGrey.at(grey);
}

GroundBorder Between(const TerrainSetup &setup, uint8_t first, uint8_t second)
{
    return setup.rules.borders.at(static_cast<size_t>(RegionOf(setup, first)) * setup.rules.areaRegions +
                                  RegionOf(setup, second));
}

/// Meadow everywhere but a lake and a forest.
Terrain Park()
{
    Terrain terrain{.material = kGrass, .steepMaterial = kRock, .areaMap = kAreas};
    terrain.areas = {TerrainArea{.flatMaterial = kMud, .grey = kLake},
                     TerrainArea{.flatMaterial = kGravel, .steepMaterial = kRock, .grey = kForest}};
    return terrain;
}

using Materials = std::vector<Core::AssetId>;

} // namespace

TEST_CASE("One material is plain ground, with nothing to work out")
{
    CHECK(Runtime::TerrainSetupOf(Terrain{.material = kGrass}).IsPlain());
    CHECK(Runtime::TerrainSetupOf(Terrain{}).IsPlain());
    // The same one everywhere is still one.
    CHECK(Runtime::TerrainSetupOf(Terrain{.material = kGrass, .steepMaterial = kGrass}).IsPlain());
    CHECK_FALSE(Runtime::TerrainSetupOf(Terrain{.material = kGrass, .steepMaterial = kRock}).IsPlain());
}

TEST_CASE("Picking a flat and a steep material is enough for slopes to get the steep one")
{
    const TerrainSetup setup = Runtime::TerrainSetupOf(Terrain{.material = kGrass, .steepMaterial = kRock});
    REQUIRE(MaterialsOf(setup, 0u) == Materials{kGrass, kRock});
    const std::vector<GroundRule> rules = RulesOf(setup, 0u);
    CHECK(rules[0] == GroundRule{.region = 0u});
    CHECK(rules[1].slope.low == Runtime::PickedTerrainValue(TerrainValue::SteepFrom, TerrainEdge::Soft));
    CHECK(rules[1].slope.fade == Runtime::PickedTerrainValue(TerrainValue::SteepFade, TerrainEdge::Soft));
    CHECK(rules[1].slope.low > 0.f);
}

TEST_CASE("Each area has its own materials, and one not set up has the map's")
{
    Terrain terrain = Park();
    terrain.areas.push_back(TerrainArea{.grey = 9u});
    terrain.areas.push_back(TerrainArea{.steepMaterial = kSnow, .grey = 10u});
    const TerrainSetup setup = Runtime::TerrainSetupOf(terrain);
    CHECK(MaterialsOf(setup, RegionOf(setup, kLake)) == Materials{kMud});
    CHECK(MaterialsOf(setup, RegionOf(setup, kForest)) == Materials{kGravel, kRock});
    // Not listed, listed with nothing picked, and with only a steep one.
    CHECK(MaterialsOf(setup, RegionOf(setup, 77u)) == Materials{kGrass, kRock});
    CHECK(MaterialsOf(setup, RegionOf(setup, 9u)) == Materials{kGrass, kRock});
    CHECK(MaterialsOf(setup, RegionOf(setup, 10u)) == Materials{kGrass, kSnow});
    CHECK(RegionOf(setup, 77u) == 0u);
    // Five regions, and each material once however many use it.
    CHECK(setup.rules.areaRegions == 5u);
    CHECK(setup.materials.size() == 5u);

    terrain.areaMap = {};
    CHECK(Runtime::TerrainSetupOf(terrain).rules.areaRegions == 1u);
}

TEST_CASE("Where two areas meet the harder edge wins, whichever has it")
{
    Terrain terrain = Park();
    terrain.edge = TerrainEdge::Wide;
    terrain.areas[0].edge = TerrainEdge::Hard;
    const TerrainSetup setup = Runtime::TerrainSetupOf(terrain);
    const float hard = Runtime::PickedTerrainValue(TerrainValue::EdgeWidth, TerrainEdge::Hard);
    const float soft = Runtime::PickedTerrainValue(TerrainValue::EdgeWidth, TerrainEdge::Soft);
    const float wide = Runtime::PickedTerrainValue(TerrainValue::EdgeWidth, TerrainEdge::Wide);
    REQUIRE(hard < soft);
    REQUIRE(soft < wide);
    CHECK(Between(setup, kLake, kForest).edge.width == hard);
    CHECK(Between(setup, kForest, kLake).edge.width == hard);
    CHECK(Between(setup, kForest, 0u).edge.width == soft);
    CHECK(Between(setup, 0u, kForest).edge.width == soft);
    // The wander comes from the same side as the width.
    CHECK(Between(setup, kLake, 0u).edge.wander ==
          Runtime::PickedTerrainValue(TerrainValue::EdgeWander, TerrainEdge::Hard));
}

TEST_CASE("A border of its own replaces the two areas' edges, with a strip between them if it has one")
{
    Terrain terrain = Park();
    terrain.borders = {TerrainBorder{.flatMaterial = kSnow, .stripWidth = 12.f, .firstGrey = kLake,
                                     .secondGrey = 0u, .edge = TerrainEdge::Hard},
                       TerrainBorder{.firstGrey = kForest, .secondGrey = kLake, .edge = TerrainEdge::Wide}};
    const TerrainSetup setup = Runtime::TerrainSetupOf(terrain);
    const GroundBorder shore = Between(setup, 0u, kLake);
    CHECK(shore == Between(setup, kLake, 0u));
    CHECK(shore.stripReach == 6.f);
    CHECK(shore.edge.width == Runtime::PickedTerrainValue(TerrainValue::EdgeWidth, TerrainEdge::Hard));
    // The strip is a region no grey can name.
    CHECK(shore.strip >= setup.rules.areaRegions);
    CHECK(MaterialsOf(setup, shore.strip) == Materials{kSnow});

    const GroundBorder woods = Between(setup, kLake, kForest);
    CHECK(woods.strip == Geometry::kNoGroundStrip);
    CHECK(woods.edge.width == Runtime::PickedTerrainValue(TerrainValue::EdgeWidth, TerrainEdge::Wide));
    CHECK(Between(setup, kForest, 0u).strip == Geometry::kNoGroundStrip);
}

TEST_CASE("A number changed by hand stays when the picks change, and the rest follow them")
{
    Terrain terrain = Park();
    terrain.changes = {TerrainChange{.value = 50.f, .what = TerrainValue::SteepFrom}};
    terrain.areas[1].changes = {TerrainChange{.value = 3.f, .what = TerrainValue::EdgeWidth}};
    for (const TerrainEdge edge : {TerrainEdge::Soft, TerrainEdge::Wide})
    {
        terrain.steepMaterial = edge == TerrainEdge::Soft ? kRock : kSnow;
        terrain.areas[1].edge = edge;
        const TerrainSetup setup = Runtime::TerrainSetupOf(terrain);
        const GroundRule steep = RulesOf(setup, 0u).at(1);
        CHECK(steep.slope.low == 50.f);
        CHECK(steep.slope.fade == Runtime::PickedTerrainValue(TerrainValue::SteepFade, edge));
        CHECK(Between(setup, kForest, 0u).edge.width == 3.f);
        CHECK(Between(setup, kForest, 0u).edge.wander == Runtime::PickedTerrainValue(TerrainValue::EdgeWander, edge));
        // One area's change is its own.
        CHECK(RulesOf(setup, RegionOf(setup, kForest)).at(1).slope.low ==
              Runtime::PickedTerrainValue(TerrainValue::SteepFrom, edge));
    }
    terrain.changes.clear();
    CHECK(RulesOf(Runtime::TerrainSetupOf(terrain), 0u).at(1).slope.low ==
          Runtime::PickedTerrainValue(TerrainValue::SteepFrom, TerrainEdge::Soft));
}

TEST_CASE("Layers go over the two picks in order, and an end that limits nothing does not fade")
{
    Terrain terrain = Park();
    terrain.layers = {TerrainLayer{.material = kSnow, .minHeight = 900.f, .heightFade = 40.f},
                      TerrainLayer{.minSlope = 10.f},
                      TerrainLayer{.material = kMud, .minSlope = 10.f, .maxSlope = 20.f}};
    const TerrainSetup setup = Runtime::TerrainSetupOf(terrain);
    // The one with no material does nothing.
    REQUIRE(MaterialsOf(setup, 0u) == Materials{kGrass, kRock, kSnow, kMud});
    const GroundRule snow = RulesOf(setup, 0u).at(2);
    CHECK(snow.height.low == 900.f);
    CHECK(snow.height.fade == 40.f);
    CHECK(snow.slope.low == Geometry::GroundRange{}.low);
    CHECK(snow.slope.high == Geometry::GroundRange{}.high);
    CHECK(RulesOf(setup, 0u).at(3).slope.high == 20.f);
    // An area with picks of its own is not covered by the map's layers.
    CHECK(MaterialsOf(setup, RegionOf(setup, kLake)) == Materials{kMud});
}

TEST_CASE("Paint is for every region, each with its mask")
{
    Terrain terrain = Park();
    terrain.paint = {TerrainPaint{.mask = kPath, .material = kGravel}, TerrainPaint{.material = kMud},
                     TerrainPaint{.mask = kPath}};
    const TerrainSetup setup = Runtime::TerrainSetupOf(terrain);
    REQUIRE(setup.masks == std::vector<Core::AssetId>{kPath});
    REQUIRE(MaterialsOf(setup, Geometry::kEveryRegion) == Materials{kGravel});
    CHECK(RulesOf(setup, Geometry::kEveryRegion).front().mask == 0u);
}

TEST_CASE("Materials past the most there may be are left out, not mistaken for others")
{
    Terrain terrain{.material = kGrass};
    for (uint32_t index = 0; index < Geometry::kMaxGroundMaterials + 5u; ++index)
    {
        terrain.layers.push_back(
            TerrainLayer{.material = Core::DerivedAssetId("materials/" + std::to_string(index) + ".amat")});
    }
    const TerrainSetup setup = Runtime::TerrainSetupOf(terrain);
    CHECK(setup.materials.size() == Geometry::kMaxGroundMaterials);
    const Materials used = MaterialsOf(setup, 0u);
    REQUIRE(used.size() == Geometry::kMaxGroundMaterials);
    for (size_t index = 1; index < used.size(); ++index)
    {
        CHECK(used[index] == terrain.layers[index - 1u].material);
    }
}
