/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestPlacedColliders.cpp
/// @brief A forest is solid where it is drawn: each copy of a kind with a
/// collision model stops what walks or falls into it, and whatever finds one
/// says which. Hiding a copy takes its body away and showing it puts it back,
/// and an edit to the forest is followed.

#include <doctest/doctest.h>

#include "LogCapture.hpp"
#include "PhysicsTestScene.hpp"

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/InternedString.hpp>
#include <Assisi/ECS/PlacedMeshes.hpp>
#include <Assisi/Geometry/PlacementList.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace Assisi;
using namespace Assisi::PhysicsTests;

namespace
{

const Core::AssetId kList = Core::DerivedAssetId("placements/forest.aplc");
const Core::AssetId kOtherList = Core::DerivedAssetId("placements/other.aplc");
const Core::AssetId kTrunk = Core::DerivedAssetId("models/trunk.gltf");
const Core::AssetId kRock = Core::DerivedAssetId("models/rock.gltf");

/// A trunk is 1 m across and 10 m high, standing on its origin; a rock is 2 m
/// across and 1 m high.
constexpr float kTrunkHalf = 0.5f;
constexpr float kTrunkHeight = 10.f;
constexpr float kRockHalf = 1.f;
constexpr float kRockHeight = 1.f;

/// Long enough for anything here to fall, settle and go to sleep.
constexpr int32_t kSettleSteps = 300;

/// The kinds of the list below, by their place in its names.
enum class Kind : uint32_t
{
    Pine,
    Oak,
    Rock,
    Bush,
    Count_,
};

/// The copies of the list below, by number. They are in two of the squares a
/// list is sorted into, and not in the order the squares come in, so a number
/// taken for a place in the sorted list shows.
enum class Copy : uint32_t
{
    FarPine,
    Pine,
    Bush,
    BigOak,
    Rock,
    Count_,
};

constexpr uint32_t Number(Copy copy)
{
    return static_cast<uint32_t>(copy);
}

/// Where each copy stands, by number.
constexpr std::array<glm::vec3, static_cast<std::size_t>(Copy::Count_)> kPlaces{
    glm::vec3(100.f, 0.f, 0.f), glm::vec3(5.f, 0.f, 0.f), glm::vec3(0.f, 0.f, 8.f), glm::vec3(10.f, 0.f, 0.f),
    glm::vec3(0.f, 0.f, -5.f)};

/// How large the big oak is.
constexpr float kBigOak = 2.f;

/// An upright block standing on its origin, as the points its hull is made of.
Geometry::CollisionModel Block(float half, float height)
{
    Geometry::CollisionModel model;
    for (const float y : {0.f, height})
    {
        for (const float x : {-half, half})
        {
            for (const float z : {-half, half})
            {
                model.positions.emplace_back(x, y, z);
            }
        }
    }
    return model;
}

Geometry::Placement At(Copy copy, Kind kind, float size = 1.f)
{
    return Geometry::Placement{.position = kPlaces[Number(copy)], .size = size, .kind = static_cast<uint32_t>(kind)};
}

Geometry::PlacementList Forest()
{
    std::expected<Geometry::PlacementList, Core::AssetError> list = Geometry::MakePlacementList(
        {"pine", "oak", "rock", "bush"},
        {At(Copy::FarPine, Kind::Pine), At(Copy::Pine, Kind::Pine), At(Copy::Bush, Kind::Bush),
         At(Copy::BigOak, Kind::Oak, kBigOak), At(Copy::Rock, Kind::Rock)});
    REQUIRE(list.has_value());
    return *std::move(list);
}

ECS::PlacedModel Solid(const char *kind, Core::AssetId collisionAsset)
{
    return ECS::PlacedModel{.kind = Core::InternedString(kind), .collisionAsset = collisionAsset};
}

/// The list above with two kinds sharing a trunk, one with its own shape and
/// one that is not solid.
ECS::PlacedMeshes Meshes()
{
    return ECS::PlacedMeshes{
        .list = kList,
        .models = {Solid("pine", kTrunk), Solid("oak", kTrunk), Solid("rock", kRock), Solid("bush", Core::AssetId{})}};
}

Physics::Collider PlacedCollider()
{
    Physics::Collider collider;
    collider.shape = Physics::ColliderShape::Placed;
    return collider;
}

/// A scene with the forest in it and its bodies built.
struct ForestScene
{
    explicit ForestScene(const ECS::Transform &transform = ECS::Transform{}, const ECS::PlacedMeshes &meshes = Meshes(),
                         const Physics::Collider &collider = PlacedCollider())
    {
        test.collision.Add(kTrunk, Block(kTrunkHalf, kTrunkHeight));
        test.collision.Add(kRock, Block(kRockHalf, kRockHeight));
        test.collision.AddList(kList, Forest());
        forest = test.scene.Create();
        REQUIRE(test.scene.Add(forest, transform) != nullptr);
        REQUIRE(test.scene.Add(forest, meshes) != nullptr);
        REQUIRE(test.scene.Add(forest, collider) != nullptr);
        test.world.Reconcile();
    }

    ECS::PlacedMeshes &Edit() { return *test.scene.GetMut<ECS::PlacedMeshes>(forest); }

    TestScene test;
    ECS::Entity forest{ECS::NullEntity};
};

/// How high above its foot a copy is aimed at.
constexpr double kAimHeight = 0.5;

/// What a ray meets that comes at @p copy from 3 m in front of it along z and
/// stops 3 m behind it.
std::optional<Physics::QueryHit> RayAt(const Physics::PhysicsWorld &world, Copy copy,
                                       const glm::dvec3 &origin = glm::dvec3(0.0))
{
    constexpr float kBefore = 3.f;
    const glm::dvec3 from = origin + glm::dvec3(kPlaces[Number(copy)]) + glm::dvec3(0.0, kAimHeight, kBefore);
    return world.CastRay(from, glm::vec3(0.f, 0.f, -2.f * kBefore), Physics::CollisionFilter{}, ECS::NullEntity);
}

/// The events of @p phase one entity had with copies of a forest, as the
/// copies' numbers in order.
std::vector<uint32_t> CopiesMet(const Physics::PhysicsWorld &world, ECS::Entity entity, Physics::ContactPhase phase)
{
    std::vector<uint32_t> met;
    for (const Physics::ContactEvent &event : world.ContactEvents())
    {
        if (event.entity == entity && event.phase == phase && event.otherPlaced.has_value())
        {
            met.push_back(*event.otherPlaced);
        }
    }
    std::ranges::sort(met);
    return met;
}

} // namespace

TEST_CASE("A ray that meets a copy says which one it is")
{
    ForestScene forest;
    for (const Copy copy : {Copy::FarPine, Copy::Pine, Copy::BigOak, Copy::Rock})
    {
        CAPTURE(Number(copy));
        const std::optional<Physics::QueryHit> hit = RayAt(forest.test.world, copy);
        REQUIRE(hit.has_value());
        CHECK(hit->entity == forest.forest);
        CHECK(hit->piece == forest.forest);
        REQUIRE(hit->placed.has_value());
        CHECK(*hit->placed == Number(copy));
    }
}

TEST_CASE("Something that is not a placed copy has no number")
{
    TestScene test;
    (void)AddFloor(test.scene);
    test.world.Reconcile();
    const std::optional<Physics::QueryHit> hit =
        test.world.CastRay({0.0, 1.0, 0.0}, {0.f, -2.f, 0.f}, Physics::CollisionFilter{}, ECS::NullEntity);
    REQUIRE(hit.has_value());
    CHECK_FALSE(hit->placed.has_value());
}

TEST_CASE("A copy is solid at its own size, and a kind with no collision model is not solid")
{
    ForestScene forest;
    constexpr double kTolerance = 0.01;
    const double oakFront = static_cast<double>(kBigOak * kTrunkHalf);
    CHECK(RayAt(forest.test.world, Copy::BigOak)->position.z == doctest::Approx(oakFront).epsilon(kTolerance));
    CHECK(RayAt(forest.test.world, Copy::Pine)->position.z ==
          doctest::Approx(static_cast<double>(kTrunkHalf)).epsilon(kTolerance));
    CHECK_FALSE(RayAt(forest.test.world, Copy::Bush).has_value());
}

TEST_CASE("A copy leans and turns as the list says")
{
    TestScene test;
    test.collision.Add(kTrunk, Block(kTrunkHalf, kTrunkHeight));
    // Rolled a quarter turn about z, so it lies along x from its foot.
    Geometry::Placement fallen;
    fallen.rotation = glm::angleAxis(glm::radians(-90.f), glm::vec3(0.f, 0.f, 1.f));
    test.collision.AddList(kList, *Geometry::MakePlacementList({"pine"}, {fallen}));
    const ECS::Entity forest = test.scene.Create();
    REQUIRE(test.scene.Add(forest, ECS::Transform{}) != nullptr);
    REQUIRE(test.scene.Add(forest, Meshes()) != nullptr);
    REQUIRE(test.scene.Add(forest, PlacedCollider()) != nullptr);
    test.world.Reconcile();

    constexpr double kAlong = 8.0;
    const glm::vec3 down(0.f, -5.f, 0.f);
    CHECK(test.world.CastRay({kAlong, 3.0, 0.0}, down, Physics::CollisionFilter{}, ECS::NullEntity).has_value());
    CHECK_FALSE(test.world.CastRay({-kAlong, 3.0, 0.0}, down, Physics::CollisionFilter{}, ECS::NullEntity).has_value());
}

TEST_CASE("Hiding a copy lets the next ray through, and showing it stops one again")
{
    ForestScene forest;
    Physics::PhysicsWorld &world = forest.test.world;
    REQUIRE(ECS::HidePlaced(forest.Edit(), Number(Copy::Pine)));
    world.Reconcile();
    CHECK_FALSE(RayAt(world, Copy::Pine).has_value());
    CHECK(RayAt(world, Copy::BigOak).has_value());
    CHECK(RayAt(world, Copy::FarPine).has_value());

    REQUIRE(ECS::ShowPlaced(forest.Edit(), Number(Copy::Pine)));
    world.Reconcile();
    const std::optional<Physics::QueryHit> hit = RayAt(world, Copy::Pine);
    REQUIRE(hit.has_value());
    CHECK(*hit->placed == Number(Copy::Pine));
    // The list is read once: only the copies hidden or shown are touched.
    CHECK(forest.test.collision.listLoads == 1u);
}

TEST_CASE("A copy hidden when the forest is made is not solid until it is shown")
{
    ECS::PlacedMeshes meshes = Meshes();
    // Twice, out of order, and with a number past the end of the list.
    constexpr uint32_t kNoSuchCopy = 4000u;
    meshes.hidden = {kNoSuchCopy, Number(Copy::Pine), Number(Copy::FarPine), Number(Copy::Pine)};
    ForestScene forest(ECS::Transform{}, meshes);
    CHECK_FALSE(RayAt(forest.test.world, Copy::Pine).has_value());
    CHECK_FALSE(RayAt(forest.test.world, Copy::FarPine).has_value());
    CHECK(RayAt(forest.test.world, Copy::BigOak).has_value());

    forest.Edit().hidden = {};
    forest.test.world.Reconcile();
    CHECK(RayAt(forest.test.world, Copy::Pine).has_value());
    CHECK(RayAt(forest.test.world, Copy::FarPine).has_value());
}

TEST_CASE("A character is stopped by a trunk and walks on once it is hidden")
{
    ForestScene forest;
    TestScene &test = forest.test;
    (void)AddFloor(test.scene);
    const ECS::Entity walker = AddCharacter(test.scene, {0.0, 0.0, 0.0});
    Step(test.world);

    constexpr float kSpeed = 4.f;
    constexpr int32_t kWalkSteps = 180;
    const double front = static_cast<double>(kPlaces[Number(Copy::Pine)].x - kTrunkHalf);
    for (int32_t i = 0; i < kWalkSteps; ++i)
    {
        Drive(test.scene, walker, {kSpeed, 0.f, 0.f}, false);
        Step(test.world);
    }
    const double stopped = test.scene.Get<ECS::Transform>(walker)->position.x;
    CHECK(stopped < front);
    CHECK(stopped > front - 1.0);

    REQUIRE(ECS::HidePlaced(forest.Edit(), Number(Copy::Pine)));
    for (int32_t i = 0; i < kWalkSteps / 3; ++i)
    {
        Drive(test.scene, walker, {kSpeed, 0.f, 0.f}, false);
        Step(test.world);
    }
    CHECK(test.scene.Get<ECS::Transform>(walker)->position.x > front + 1.0);
}

TEST_CASE("What rests on a copy falls when it is hidden, and is pushed out when one appears in it")
{
    ForestScene forest;
    TestScene &test = forest.test;
    (void)AddFloor(test.scene);
    const glm::dvec3 above = glm::dvec3(kPlaces[Number(Copy::Rock)]) + glm::dvec3(0.0, 1.5, 0.0);
    const ECS::Entity box = AddBody(test.scene, above, Box(glm::vec3(0.4f), false));
    Step(test.world, kSettleSteps);
    REQUIRE(test.scene.Get<ECS::Transform>(box)->position.y > static_cast<double>(kRockHeight));
    REQUIRE_FALSE(test.world.IsBodyActive(box));

    REQUIRE(ECS::HidePlaced(forest.Edit(), Number(Copy::Rock)));
    Step(test.world, kSettleSteps);
    CHECK(test.scene.Get<ECS::Transform>(box)->position.y < static_cast<double>(kRockHeight));
    REQUIRE_FALSE(test.world.IsBodyActive(box));

    REQUIRE(ECS::ShowPlaced(forest.Edit(), Number(Copy::Rock)));
    test.world.Reconcile();
    CHECK(test.world.IsBodyActive(box));
}

TEST_CASE("Each copy touched is a contact of its own, and hiding one ends only its own")
{
    // Two rocks a ball rests on at once.
    TestScene test;
    test.collision.Add(kRock, Block(kRockHalf, kRockHeight));
    constexpr float kApart = 1.1f;
    Geometry::Placement left;
    left.position = glm::vec3(-kApart, 0.f, 0.f);
    Geometry::Placement right;
    right.position = glm::vec3(kApart, 0.f, 0.f);
    test.collision.AddList(kList, *Geometry::MakePlacementList({"rock"}, {left, right}));
    const ECS::Entity forest = test.scene.Create();
    REQUIRE(test.scene.Add(forest, ECS::Transform{}) != nullptr);
    REQUIRE(test.scene.Add(forest, Meshes()) != nullptr);
    REQUIRE(test.scene.Add(forest, PlacedCollider()) != nullptr);
    const ECS::Entity ball = AddBody(test.scene, {0.0, 2.2, 0.0}, Ball(1.f, false));

    std::vector<uint32_t> entered;
    bool named = true;
    for (int32_t i = 0; i < kSettleSteps; ++i)
    {
        Step(test.world);
        const std::vector<uint32_t> met = CopiesMet(test.world, ball, Physics::ContactPhase::Enter);
        entered.insert(entered.end(), met.begin(), met.end());
        for (const Physics::ContactEvent &event : test.world.ContactEvents())
        {
            // The forest's own side says which of it was touched, and the ball's
            // side says the ball is no copy.
            named = named && event.placed.has_value() == (event.entity == forest) &&
                    event.otherPlaced.has_value() == (event.other == forest);
        }
    }
    std::ranges::sort(entered);
    CHECK(entered == std::vector<uint32_t>{0u, 1u});
    CHECK(named);
    CHECK(test.world.IsTouching(ball, forest));
    CHECK(test.world.IsTouching(forest, ball));
    std::vector<ECS::Entity> touching;
    test.world.Touching(forest, touching);
    CHECK(touching == std::vector<ECS::Entity>{ball});

    REQUIRE(ECS::HidePlaced(*test.scene.GetMut<ECS::PlacedMeshes>(forest), 1u));
    Step(test.world);
    CHECK(CopiesMet(test.world, ball, Physics::ContactPhase::Exit) == std::vector<uint32_t>{1u});
}

TEST_CASE("A sweep or an overlap across several copies finds each of them")
{
    ForestScene forest;
    const Physics::Collider probe = Box(glm::vec3(0.4f), true).collider;
    std::vector<Physics::QueryHit> hits;
    forest.test.world.CastShapeAll(probe, Physics::Pose{.position = {0.0, kAimHeight, 0.0}}, {20.f, 0.f, 0.f},
                                   ECS::NullEntity, hits);
    REQUIRE(hits.size() == 2u);
    CHECK(hits[0].placed == Number(Copy::Pine));
    CHECK(hits[1].placed == Number(Copy::BigOak));

    forest.test.world.CastRayAll({0.0, kAimHeight, 0.0}, {20.f, 0.f, 0.f}, Physics::CollisionFilter{}, ECS::NullEntity,
                                 hits);
    REQUIRE(hits.size() == 2u);
    CHECK(hits[0].placed == Number(Copy::Pine));
    CHECK(hits[1].placed == Number(Copy::BigOak));

    const Physics::Collider wide = Box(glm::vec3(6.f, 0.2f, 0.2f), true).collider;
    forest.test.world.OverlapAll(wide, Physics::Pose{.position = {7.5, kAimHeight, 0.0}}, ECS::NullEntity, hits);
    CHECK(hits.size() == 2u);
}

TEST_CASE("A query told to ignore the forest, and a body told to, pass through every copy")
{
    ForestScene forest;
    TestScene &test = forest.test;
    const glm::dvec3 before = glm::dvec3(kPlaces[Number(Copy::Pine)]) + glm::dvec3(0.0, kAimHeight, 3.0);
    CHECK_FALSE(test.world.CastRay(before, {0.f, 0.f, -6.f}, Physics::CollisionFilter{}, forest.forest).has_value());

    (void)AddFloor(test.scene);
    const glm::dvec3 above = glm::dvec3(kPlaces[Number(Copy::Rock)]) + glm::dvec3(0.0, 3.0, 0.0);
    const ECS::Entity box = AddBody(test.scene, above, Box(glm::vec3(0.3f), false));
    test.world.IgnoreCollision(box, forest.forest, true);
    Step(test.world, kSettleSteps);
    CHECK(test.scene.Get<ECS::Transform>(box)->position.y < static_cast<double>(kRockHeight));
}

TEST_CASE("Moving the forest moves every copy, and turning or scaling it does nothing")
{
    const glm::dvec3 origin(300.0, 20.0, -40.0);
    ForestScene forest(ECS::Transform{.position = origin});
    Physics::PhysicsWorld &world = forest.test.world;
    CHECK(RayAt(world, Copy::Pine, origin).has_value());
    CHECK_FALSE(RayAt(world, Copy::Pine).has_value());

    ECS::Transform &transform = *forest.test.scene.GetMut<ECS::Transform>(forest.forest);
    transform.position = glm::dvec3(0.0);
    transform.rotation = glm::angleAxis(1.f, glm::vec3(0.f, 1.f, 0.f));
    transform.scale = glm::vec3(3.f);
    world.Reconcile();
    CHECK_FALSE(RayAt(world, Copy::Pine, origin).has_value());
    const std::optional<Physics::QueryHit> hit = RayAt(world, Copy::Pine);
    REQUIRE(hit.has_value());
    CHECK(*hit->placed == Number(Copy::Pine));
    CHECK(hit->position.z == doctest::Approx(static_cast<double>(kTrunkHalf)).epsilon(0.01));
}

TEST_CASE("Editing the forest's models, list or channel builds it again")
{
    ForestScene forest;
    Physics::PhysicsWorld &world = forest.test.world;
    forest.Edit().models[static_cast<std::size_t>(Kind::Bush)].collisionAsset = kRock;
    world.Reconcile();
    CHECK(RayAt(world, Copy::Bush).has_value());

    forest.Edit().models[static_cast<std::size_t>(Kind::Pine)].collisionAsset = Core::AssetId{};
    world.Reconcile();
    CHECK_FALSE(RayAt(world, Copy::Pine).has_value());
    CHECK(RayAt(world, Copy::BigOak).has_value());

    forest.test.collision.AddList(kOtherList, *Geometry::MakePlacementList({"rock"}, {Geometry::Placement{}}));
    forest.Edit().list = kOtherList;
    world.Reconcile();
    CHECK_FALSE(RayAt(world, Copy::BigOak).has_value());
    const glm::dvec3 above(0.0, 5.0, 0.0);
    const glm::vec3 down(0.f, -10.f, 0.f);
    CHECK(world.CastRay(above, down, Physics::CollisionFilter{}, ECS::NullEntity).has_value());

    forest.test.scene.GetMut<Physics::Collider>(forest.forest)->collidesWith = {};
    world.Reconcile();
    CHECK_FALSE(world.CastRay(above, down, Physics::CollisionFilter{}, ECS::NullEntity).has_value());
}

TEST_CASE("How a kind is drawn does not build its bodies again")
{
    ForestScene forest;
    forest.Edit().models.front().options = {};
    forest.test.world.Reconcile();
    CHECK(forest.test.collision.listLoads == 1u);
    CHECK(RayAt(forest.test.world, Copy::Pine).has_value());
}

TEST_CASE("A forest stops being solid when its collider goes, is turned off, or has nothing to place")
{
    for (const int32_t way : {0, 1, 2, 3})
    {
        CAPTURE(way);
        ForestScene forest;
        ECS::Scene &scene = forest.test.scene;
        switch (way)
        {
        case 0:
            scene.Remove<Physics::Collider>(forest.forest);
            break;
        case 1:
            scene.GetMut<Physics::Collider>(forest.forest)->enabled = false;
            break;
        case 2:
            scene.Remove<ECS::PlacedMeshes>(forest.forest);
            break;
        default:
            scene.Destroy(forest.forest);
            scene.FlushDestroyed();
            break;
        }
        forest.test.world.Reconcile();
        CHECK_FALSE(RayAt(forest.test.world, Copy::Pine).has_value());
        CHECK_FALSE(RayAt(forest.test.world, Copy::FarPine).has_value());
    }
}

TEST_CASE("A forest turned off and on again is solid with the same copies hidden")
{
    ForestScene forest;
    REQUIRE(ECS::HidePlaced(forest.Edit(), Number(Copy::Pine)));
    forest.test.world.Reconcile();
    forest.test.scene.GetMut<Physics::Collider>(forest.forest)->enabled = false;
    forest.test.world.Reconcile();
    forest.test.scene.GetMut<Physics::Collider>(forest.forest)->enabled = true;
    forest.test.world.Reconcile();
    CHECK_FALSE(RayAt(forest.test.world, Copy::Pine).has_value());
    CHECK(RayAt(forest.test.world, Copy::BigOak).has_value());
}

TEST_CASE("Building every body again keeps the forest")
{
    ForestScene forest;
    forest.test.world.InvalidateCollisionAssets();
    CHECK(RayAt(forest.test.world, Copy::Pine).has_value());
    CHECK(forest.test.collision.listLoads == 2u);
}

TEST_CASE("A solid copy says where it stands, hidden or not, and any other number says nothing")
{
    ForestScene forest;
    const std::optional<Physics::PlacedCopy> oak = forest.test.world.PlacedCopyOf(forest.forest, Number(Copy::BigOak));
    REQUIRE(oak.has_value());
    CHECK(oak->kind.View() == "oak");
    CHECK(oak->size == doctest::Approx(kBigOak));
    CHECK(glm::distance(oak->position, glm::dvec3(kPlaces[Number(Copy::BigOak)])) < 1e-5);
    const std::optional<Physics::PlacedCopy> far = forest.test.world.PlacedCopyOf(forest.forest, Number(Copy::FarPine));
    REQUIRE(far.has_value());
    CHECK(far->kind.View() == "pine");
    CHECK(far->size == doctest::Approx(1.f));

    REQUIRE(ECS::HidePlaced(forest.Edit(), Number(Copy::BigOak)));
    forest.test.world.Reconcile();
    CHECK(forest.test.world.PlacedCopyOf(forest.forest, Number(Copy::BigOak)).has_value());

    CHECK_FALSE(forest.test.world.PlacedCopyOf(forest.forest, Number(Copy::Bush)).has_value());
    CHECK_FALSE(forest.test.world.PlacedCopyOf(forest.forest, Number(Copy::Count_)).has_value());
    CHECK_FALSE(forest.test.world.PlacedCopyOf(AddFloor(forest.test.scene), 0u).has_value());
}

TEST_CASE("A list that changed is read again, and nothing else is built again")
{
    ForestScene forest;
    TestScene &test = forest.test;
    (void)AddFloor(test.scene);
    const ECS::Entity box = AddBody(test.scene, {-5.0, 0.5, 0.0}, Box(glm::vec3(0.4f), false));
    Step(test.world, kSettleSteps);
    REQUIRE_FALSE(test.world.IsBodyActive(box));
    REQUIRE(ECS::HidePlaced(forest.Edit(), Number(Copy::BigOak)));

    test.collision.AddList(
        kList, *Geometry::MakePlacementList({"pine"}, {At(Copy::BigOak, Kind::Pine), At(Copy::Pine, Kind::Pine)}));
    test.world.Reconcile();
    CHECK(RayAt(test.world, Copy::FarPine).has_value());
    test.world.ReloadCollisionAsset(kList);
    test.world.Reconcile();
    CHECK_FALSE(RayAt(test.world, Copy::FarPine).has_value());
    const std::optional<Physics::QueryHit> hit = RayAt(test.world, Copy::Pine);
    REQUIRE(hit.has_value());
    CHECK(hit->placed == 1u);
    CHECK(test.collision.listLoads == 2u);
    CHECK(test.collision.loads == 2u);
    CHECK_FALSE(test.world.IsBodyActive(box));

    test.world.ReloadCollisionAsset(kOtherList);
    test.world.Reconcile();
    CHECK(test.collision.listLoads == 2u);
}

TEST_CASE("A forest on the Trigger channel reports what enters a copy and stops nothing")
{
    Physics::Collider collider = PlacedCollider();
    collider.channel = Physics::CollisionChannel::Trigger;
    ForestScene forest(ECS::Transform{}, Meshes(), collider);
    TestScene &test = forest.test;
    (void)AddFloor(test.scene);
    const glm::dvec3 above = glm::dvec3(kPlaces[Number(Copy::Rock)]) + glm::dvec3(0.0, 3.0, 0.0);
    const ECS::Entity box = AddBody(test.scene, above, Box(glm::vec3(0.3f), false));
    std::vector<uint32_t> entered;
    for (int32_t i = 0; i < kSettleSteps; ++i)
    {
        Step(test.world);
        const std::vector<uint32_t> met = CopiesMet(test.world, box, Physics::ContactPhase::Enter);
        entered.insert(entered.end(), met.begin(), met.end());
    }
    CHECK(entered == std::vector<uint32_t>{Number(Copy::Rock)});
    CHECK(test.scene.Get<ECS::Transform>(box)->position.y < static_cast<double>(kRockHeight));
}

TEST_CASE("A forest's friction and bounce are its collider's")
{
    Physics::Collider collider = PlacedCollider();
    collider.restitution = 1.f;
    ForestScene forest(ECS::Transform{}, Meshes(), collider);
    TestScene &test = forest.test;
    const glm::dvec3 above = glm::dvec3(kPlaces[Number(Copy::Rock)]) + glm::dvec3(0.0, 4.0, 0.0);
    const ECS::Entity ball = AddBody(test.scene, above, Ball(0.3f, false));
    constexpr int32_t kFallSteps = 90;
    bool rose = false;
    for (int32_t i = 0; i < kFallSteps; ++i)
    {
        Step(test.world);
        rose = rose || test.scene.Get<Physics::BodyState>(ball)->linearVelocity.y > 2.f;
    }
    CHECK(rose);
}

TEST_CASE("A forest on or below something that moves is refused")
{
    for (const bool below : {false, true})
    {
        CAPTURE(below);
        const Tests::LogCapture log;
        ForestScene forest;
        ECS::Scene &scene = forest.test.scene;
        ECS::Entity mover = forest.forest;
        if (below)
        {
            mover = AddBody(scene, {0.0, 50.0, 0.0}, Box(glm::vec3(0.5f), false));
            REQUIRE(scene.Add(forest.forest, ECS::Parent{.parent = mover}) != nullptr);
        }
        else
        {
            REQUIRE(scene.Add(mover, Physics::RigidBody{}) != nullptr);
        }
        forest.test.world.Reconcile();
        CHECK_FALSE(RayAt(forest.test.world, Copy::Pine).has_value());
        CHECK(log.Mentions("that shape never moves"));
    }
}

TEST_CASE("The log says why a forest is not solid")
{
    SUBCASE("nothing says what is placed")
    {
        const Tests::LogCapture log;
        TestScene test;
        (void)AddBody(test.scene, {0.0, 0.0, 0.0}, BodySpec{.collider = PlacedCollider(), .rigidBody = {}});
        test.world.Reconcile();
        CHECK(log.Mentions("no PlacedMeshes"));
    }
    SUBCASE("no model has a shape")
    {
        const Tests::LogCapture log;
        ECS::PlacedMeshes meshes = Meshes();
        for (ECS::PlacedModel &model : meshes.models)
        {
            model.collisionAsset = Core::AssetId{};
        }
        ForestScene forest(ECS::Transform{}, meshes);
        CHECK(log.Mentions("nothing in it is solid"));
    }
    SUBCASE("the world is full")
    {
        const Tests::LogCapture log;
        constexpr uint32_t kRoomFor = 2u;
        TestScene test(kRoomFor);
        test.collision.Add(kTrunk, Block(kTrunkHalf, kTrunkHeight));
        test.collision.AddList(kList, Forest());
        const ECS::Entity forest = test.scene.Create();
        REQUIRE(test.scene.Add(forest, ECS::Transform{}) != nullptr);
        REQUIRE(test.scene.Add(forest, Meshes()) != nullptr);
        REQUIRE(test.scene.Add(forest, PlacedCollider()) != nullptr);
        test.world.Reconcile();
        CHECK(log.Mentions("at most 2 bodies"));
        CHECK(RayAt(test.world, Copy::FarPine).has_value());
        CHECK_FALSE(RayAt(test.world, Copy::BigOak).has_value());
    }
}

TEST_CASE("A forest has no one body to ask about or to move")
{
    ForestScene forest;
    Physics::PhysicsWorld &world = forest.test.world;
    CHECK_FALSE(world.HasBody(forest.forest));
    CHECK(world.BodyOf(forest.forest) == ECS::NullEntity);
    world.AddImpulse(forest.forest, {10.f, 0.f, 0.f});
    Step(world);
    CHECK(RayAt(world, Copy::Pine).has_value());
}

TEST_CASE("The outlines of a forest are of the solid copies near the point asked about")
{
    ForestScene forest(ECS::Transform{.position = {1000.0, 0.0, 0.0}});
    std::vector<glm::vec3> edges;
    forest.test.world.PlacedEdges(forest.forest, {1000.0, 0.0, 0.0}, edges);
    // Twelve edges of two ends for each block: a pine, an oak and a rock. The
    // other pine is too far off, and the bush is not solid.
    constexpr std::size_t kBlockCorners = 24u;
    REQUIRE(edges.size() == 3u * kBlockCorners);
    const float highest = std::ranges::max(edges, {}, [](const glm::vec3 &corner) { return corner.y; }).y;
    CHECK(highest == doctest::Approx(kBigOak * kTrunkHeight).epsilon(0.01));
    const float furthest = std::ranges::max(edges, {}, [](const glm::vec3 &corner) { return corner.x; }).x;
    CHECK(furthest == doctest::Approx(kPlaces[Number(Copy::BigOak)].x + kBigOak * kTrunkHalf).epsilon(0.01));
}
