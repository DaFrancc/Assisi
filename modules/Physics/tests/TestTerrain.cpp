/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestTerrain.cpp
/// @brief Ground collides where it is drawn: at every height of its heightmap
/// and along the same split of each square, wherever its entity is. A body
/// rests on it, a character crosses it, an edit to its Terrain is followed, and
/// it is refused on anything that moves.

#include <doctest/doctest.h>

#include "LogCapture.hpp"
#include "PhysicsTestScene.hpp"

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/ECS/Terrain.hpp>
#include <Assisi/Geometry/Heightmap.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <future>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

using namespace Assisi;
using namespace Assisi::PhysicsTests;

namespace
{

/// Heights along a side of the maps here.
constexpr uint32_t kSize = 65u;

/// How far a hit may be from the drawn ground, as a share of the height of the
/// few squares around it: collision keeps each height in 255 steps between the
/// lowest and highest of them, and answers from the middle of a step.
constexpr double kHeightShare = 0.6 / 255.0;

/// The smooth hills rise no more than this across those few squares (m).
constexpr double kHillsBlockRise = 6.0;

const Core::AssetId kRough = Core::DerivedAssetId("heightmaps/rough.png");
const Core::AssetId kHills = Core::DerivedAssetId("heightmaps/hills.png");
const Core::AssetId kFlat = Core::DerivedAssetId("heightmaps/flat.png");
const Core::AssetId kMissing = Core::DerivedAssetId("heightmaps/absent.png");

/// A heightmap as high at each point as @p heightAt says, from 0 to 1.
template <typename HeightAt> Geometry::Heightmap MapOf(uint32_t size, HeightAt heightAt)
{
    std::vector<uint16_t> heights;
    heights.reserve(static_cast<std::size_t>(size) * size);
    for (uint32_t z = 0; z < size; ++z)
    {
        for (uint32_t x = 0; x < size; ++x)
        {
            heights.push_back(static_cast<uint16_t>(std::lround(heightAt(x, z) * Geometry::kHeightmapMaxHeight)));
        }
    }
    std::expected<Geometry::Heightmap, Core::AssetError> map = Geometry::MakeHeightmap(std::move(heights), size);
    REQUIRE(map.has_value());
    return *std::move(map);
}

/// Unrelated neighbours, so which way a square is split shows, and so does a
/// row taken for a column.
Geometry::Heightmap Rough()
{
    return MapOf(kSize, [](uint32_t x, uint32_t z)
                 {
                     constexpr uint32_t kSteps = 101u;
                     return static_cast<float>((x * 37u + z * z * 11u) % kSteps) / static_cast<float>(kSteps);
                 });
}

/// Smooth hills no steeper than a character walks, over a map as wide as 257
/// heights two metres apart and 40 metres high.
constexpr uint32_t kHillsSize = 257u;
constexpr float kHillsWidth = 512.f;
constexpr float kHillsHeight = 40.f;

Geometry::Heightmap Hills()
{
    return MapOf(kHillsSize, [](uint32_t x, uint32_t z)
                 {
                     const float across = std::sin(static_cast<float>(x) * 0.09f);
                     const float along = std::cos(static_cast<float>(z) * 0.07f);
                     return 0.5f + 0.25f * across + 0.2f * along * across;
                 });
}

Geometry::Heightmap Flat(float height)
{
    return MapOf(kSize, [height](uint32_t, uint32_t) { return height; });
}

Physics::Collider GroundCollider()
{
    Physics::Collider collider;
    collider.shape = Physics::ColliderShape::Terrain;
    return collider;
}

ECS::Entity AddGround(ECS::Scene &scene, const ECS::Transform &transform, const ECS::Terrain &terrain)
{
    const ECS::Entity entity = scene.Create();
    REQUIRE(scene.Add(entity, transform) != nullptr);
    REQUIRE(scene.Add(entity, terrain) != nullptr);
    REQUIRE(scene.Add(entity, GroundCollider()) != nullptr);
    return entity;
}

/// The height @p terrain is drawn at, @p x and @p z metres from its middle: on
/// the one of the square's two triangles the point is over, which the drawn
/// ground splits from its lowest x and z to its highest.
double DrawnHeight(const Geometry::Heightmap &map, const ECS::Terrain &terrain, double x, double z)
{
    const double spacing = static_cast<double>(terrain.width) / (map.size - 1u);
    const double column = (x + 0.5 * static_cast<double>(terrain.width)) / spacing;
    const double row = (z + 0.5 * static_cast<double>(terrain.width)) / spacing;
    const uint32_t left = std::min(static_cast<uint32_t>(column), map.size - 2u);
    const uint32_t top = std::min(static_cast<uint32_t>(row), map.size - 2u);
    const double u = column - left;
    const double v = row - top;
    const double from = map.At(left, top);
    const double to = map.At(left + 1u, top + 1u);
    const double side = v >= u ? map.At(left, top + 1u) : map.At(left + 1u, top);
    const double share =
        v >= u ? from + v * (side - from) + u * (to - side) : from + u * (side - from) + v * (to - side);
    const double range = static_cast<double>(terrain.highest) - static_cast<double>(terrain.lowest);
    return static_cast<double>(terrain.lowest) + share / static_cast<double>(Geometry::kHeightmapMaxHeight) * range;
}

/// Where a ray straight down from high over @p place first meets anything.
std::optional<Physics::QueryHit> DropRay(const Physics::PhysicsWorld &world, const glm::dvec3 &place)
{
    constexpr double kAbove = 500.0;
    return world.CastRay(place + glm::dvec3(0.0, kAbove, 0.0), glm::vec3(0.f, static_cast<float>(-2.0 * kAbove), 0.f),
                         Physics::CollisionFilter{}, ECS::NullEntity);
}

/// The height rays meet at the middle of the world.
std::optional<double> HeightAtMiddle(const Physics::PhysicsWorld &world)
{
    // Off the diagonal, where one triangle is hit and not the edge of two.
    const std::optional<Physics::QueryHit> hit = DropRay(world, glm::dvec3(0.3, 0.0, 0.1));
    return hit.has_value() ? std::optional<double>(hit->position.y) : std::nullopt;
}

/// Checks a grid of rays over @p ground against the height it is drawn at.
void CheckHeights(const Physics::PhysicsWorld &world, ECS::Entity ground, const glm::dvec3 &middle,
                  const Geometry::Heightmap &map, const ECS::Terrain &terrain)
{
    // Not a whole number of squares, so the rays fall all over both triangles.
    const double step = static_cast<double>(terrain.width) / 47.0;
    const double edge = 0.499 * static_cast<double>(terrain.width);
    double worst = 0.0;
    uint32_t missed = 0;
    for (double z = -edge; z <= edge; z += step)
    {
        for (double x = -edge; x <= edge; x += step)
        {
            const std::optional<Physics::QueryHit> hit = DropRay(world, middle + glm::dvec3(x, 0.0, z));
            if (!hit.has_value() || hit->entity != ground)
            {
                ++missed;
                continue;
            }
            worst = std::max(worst, std::abs(hit->position.y - middle.y - DrawnHeight(map, terrain, x, z)));
        }
    }
    CHECK(missed == 0u);
    // Rough ground goes from its lowest to its highest within any few squares.
    CHECK(worst < kHeightShare * static_cast<double>(terrain.highest - terrain.lowest));
}

/// A pool of one worker that starts nothing until it is let go, so what a build
/// leaves in place while it waits can be looked at.
class HeldWorker
{
  public:
    HeldWorker()
    {
        const std::shared_future<void> opened = _gate.get_future().share();
        jobs.Run(Core::Pool::Worker, [opened]() { opened.wait(); });
    }

    ~HeldWorker() { LetGo(); }

    HeldWorker(const HeldWorker &) = delete;
    HeldWorker &operator=(const HeldWorker &) = delete;

    void LetGo()
    {
        if (!_open)
        {
            _gate.set_value();
            _open = true;
        }
    }

    /// Lets go and waits for everything queued.
    void Finish()
    {
        LetGo();
        jobs.Shutdown();
    }

    Core::JobSystem jobs{1u};

  private:
    std::promise<void> _gate;
    bool _open = false;
};

} // namespace

TEST_CASE("Terrain: a ray meets the ground where it is drawn, on both halves of each square")
{
    TestScene test;
    test.collision.AddHeightmap(kRough, Rough());
    const ECS::Terrain terrain{.heightmap = kRough, .width = 128.f, .lowest = -5.f, .highest = 25.f};
    const ECS::Entity ground = AddGround(test.scene, ECS::Transform{}, terrain);
    test.world.Reconcile();
    CheckHeights(test.world, ground, glm::dvec3(0.0), Rough(), terrain);
    // And there is nothing past its edges.
    CHECK_FALSE(DropRay(test.world, glm::dvec3(64.5, 0.0, 0.0)).has_value());
    CHECK_FALSE(DropRay(test.world, glm::dvec3(0.0, 0.0, -64.5)).has_value());
}

TEST_CASE("Terrain: the ground follows its entity's place and ignores its turn, scale and offset, as drawn")
{
    TestScene test;
    test.collision.AddHeightmap(kRough, Rough());
    const glm::dvec3 middle(20000.0, 30.0, -15000.0);
    const ECS::Terrain terrain{.heightmap = kRough, .width = 128.f, .highest = 25.f};
    const ECS::Transform transform{.position = middle,
                                   .rotation = glm::angleAxis(0.7f, glm::normalize(glm::vec3(1.f, 2.f, 0.f))),
                                   .scale = glm::vec3(3.f, 0.5f, 2.f)};
    const ECS::Entity ground = AddGround(test.scene, transform, terrain);
    test.scene.GetMut<Physics::Collider>(ground)->offsetPosition = glm::vec3(0.f, 7.f, 0.f);
    test.world.Reconcile();
    CheckHeights(test.world, ground, middle, Rough(), terrain);

    // Turned, scaled and moved again once built.
    const glm::dvec3 moved = middle + glm::dvec3(40.0, -3.0, 9.0);
    ECS::Transform &edited = *test.scene.GetMut<ECS::Transform>(ground);
    edited.position = moved;
    edited.rotation = glm::angleAxis(1.2f, glm::vec3(0.f, 0.f, 1.f));
    edited.scale = glm::vec3(0.1f);
    test.world.Reconcile();
    CheckHeights(test.world, ground, moved, Rough(), terrain);
}

TEST_CASE("Terrain: ground of several height fields is whole, along their joins and across them")
{
    // Twice as wide as the largest height field, and smooth.
    constexpr uint32_t kLargeSize = 2049u;
    TestScene test;
    const Geometry::Heightmap map = MapOf(kLargeSize, [](uint32_t x, uint32_t z)
                                          {
                                              return 0.5f + 0.4f * std::sin(static_cast<float>(x) * 0.031f) *
                                                     std::cos(static_cast<float>(z) * 0.023f);
                                          });
    test.collision.AddHeightmap(kHills, map);
    const ECS::Terrain terrain{.heightmap = kHills, .width = 2048.f, .highest = 30.f};
    const ECS::Entity ground = AddGround(test.scene, ECS::Transform{}, terrain);
    test.world.Reconcile();
    CheckHeights(test.world, ground, glm::dvec3(0.0), map, terrain);

    constexpr int32_t kRays = 200;
    double worst = 0.0;
    uint32_t missed = 0;
    for (int32_t ray = 0; ray < kRays; ++ray)
    {
        // Along one join, and a hair to each side of the other.
        const double along = -1000.0 + 9.7 * static_cast<double>(ray);
        const double beside = static_cast<double>(ray % 3 - 1) * 1e-4;
        for (const glm::dvec3 &place : {glm::dvec3(0.0, 0.0, along), glm::dvec3(along, 0.0, beside)})
        {
            const std::optional<Physics::QueryHit> hit = DropRay(test.world, place);
            missed += hit.has_value() ? 0u : 1u;
            const double drawn = DrawnHeight(map, terrain, place.x, place.z);
            worst = std::max(worst, hit.has_value() ? std::abs(hit->position.y - drawn) : 0.0);
        }
    }
    CHECK(missed == 0u);
    CHECK(worst < kHeightShare * kHillsBlockRise);

    // Outlined on both sides of a join.
    std::vector<glm::vec3> edges;
    test.world.TerrainEdges(ground, glm::dvec3(0.0), edges);
    CHECK(std::ranges::any_of(edges, [](const glm::vec3 &point) { return point.x < -20.f && point.z < -20.f; }));
    CHECK(std::ranges::any_of(edges, [](const glm::vec3 &point) { return point.x > 20.f && point.z > 20.f; }));
}

TEST_CASE("Terrain: a box slides and a ball rolls across the join of two height fields unhindered")
{
    constexpr uint32_t kLargeSize = 2049u;
    TestScene test;
    test.collision.AddHeightmap(kFlat, MapOf(kLargeSize, [](uint32_t, uint32_t) { return 0.5f; }));
    const ECS::Entity ground =
        AddGround(test.scene, ECS::Transform{}, ECS::Terrain{.heightmap = kFlat, .width = 2048.f, .highest = 20.f});
    test.scene.GetMut<Physics::Collider>(ground)->friction = 0.f;

    // The same shove for one that meets the join and one that never does.
    const auto slide = [&test](const BodySpec &spec, double height, double x)
                       {
                           const ECS::Entity body = AddBody(test.scene, {x, 10.0 + height, 3.3}, spec);
                           test.scene.GetMut<Physics::BodyState>(body)->linearVelocity = glm::vec3(12.f, 0.f, 1.f);
                           return body;
                       };
    const ECS::Entity boxAcross = slide(Box(glm::vec3(0.5f), false), 0.5, -10.0);
    const ECS::Entity boxClear = slide(Box(glm::vec3(0.5f), false), 0.5, 200.0);
    const ECS::Entity ballAcross = slide(Ball(0.3f, false), 0.3, -14.0);
    const ECS::Entity ballClear = slide(Ball(0.3f, false), 0.3, 300.0);
    constexpr int32_t kSlideSteps = 120;
    double highest = 0.0;
    for (int32_t step = 0; step < kSlideSteps; ++step)
    {
        Step(test.world);
        highest = std::max(highest, test.scene.Get<ECS::Transform>(boxAcross)->position.y - 10.5);
    }
    constexpr double kApart = 0.02;
    const auto wentAsFar = [&test](ECS::Entity body, double from, ECS::Entity other, double otherFrom)
                           {
                               return std::abs((test.scene.Get<ECS::Transform>(body)->position.x - from) -
                                               (test.scene.Get<ECS::Transform>(other)->position.x - otherFrom));
                           };
    CHECK(test.scene.Get<ECS::Transform>(boxAcross)->position.x > 5.0);
    CHECK(wentAsFar(boxAcross, -10.0, boxClear, 200.0) < kApart);
    CHECK(wentAsFar(ballAcross, -14.0, ballClear, 300.0) < kApart);
    CHECK(highest < kApart);
}

TEST_CASE("Terrain: a dropped box comes to rest on the ground")
{
    TestScene test;
    test.collision.AddHeightmap(kFlat, Flat(0.5f));
    (void)AddGround(test.scene, ECS::Transform{}, ECS::Terrain{.heightmap = kFlat, .width = 128.f, .highest = 20.f});
    const ECS::Entity box = AddBody(test.scene, {1.0, 12.0, 0.6}, Box(glm::vec3(0.5f), false));
    constexpr int32_t kSettleSteps = 240;
    constexpr double kRestTolerance = 0.02;
    Step(test.world, kSettleSteps);
    CHECK(std::abs(test.scene.Get<ECS::Transform>(box)->position.y - 10.5) < kRestTolerance);
    CHECK(test.scene.Get<Physics::BodyState>(box)->asleep);
}

TEST_CASE("Terrain: a character crosses hills without sinking, floating or stopping")
{
    TestScene test;
    const Geometry::Heightmap hills = Hills();
    test.collision.AddHeightmap(kHills, hills);
    const ECS::Terrain terrain{.heightmap = kHills, .width = kHillsWidth, .highest = kHillsHeight};
    (void)AddGround(test.scene, ECS::Transform{}, terrain);

    // Off the diagonal and off both axes, so it crosses edges of every kind.
    const glm::vec3 heading = glm::normalize(glm::vec3(1.f, 0.f, 0.37f));
    const glm::dvec3 start(-200.0, DrawnHeight(hills, terrain, -200.0, -80.0), -80.0);
    const ECS::Entity walker = AddCharacter(test.scene, start);
    constexpr int32_t kSettleSteps = 60;
    Step(test.world, kSettleSteps);

    constexpr int32_t kWalkSteps = 3600;
    // A round foot on a slope touches it to one side, so the point below the
    // feet's middle is lower than the feet.
    constexpr double kMostAbove = 0.12;
    constexpr double kMostBelow = 0.02;
    // Uphill is slower, and nothing here is steep enough to halve it.
    constexpr float kLeastShare = 0.5f;
    const float speed = WalkSpeedOf(test.scene, walker);
    double above = 0.0;
    double below = 0.0;
    float slowest = speed;
    int32_t inAir = 0;
    for (int32_t step = 0; step < kWalkSteps; ++step)
    {
        Drive(test.scene, walker, heading * speed, /*jump=*/ false);
        Step(test.world);
        const glm::dvec3 feet = test.scene.Get<ECS::Transform>(walker)->position;
        const double gap = feet.y - DrawnHeight(hills, terrain, feet.x, feet.z);
        above = std::max(above, gap);
        below = std::max(below, -gap);
        const Physics::CharacterState state = StateOf(test.scene, walker);
        inAir += state.ground != Physics::GroundState::OnGround ? 1 : 0;
        if (step > kSettleSteps)
        {
            slowest = std::min(slowest, glm::dot(state.velocity, heading));
        }
    }
    CHECK(above < kMostAbove);
    CHECK(below < kMostBelow);
    CHECK(inAir == 0);
    CHECK(slowest > kLeastShare * speed);
    const glm::dvec3 end = test.scene.Get<ECS::Transform>(walker)->position;
    CHECK(glm::length(glm::dvec2(end.x - start.x, end.z - start.z)) > 200.0);
}

TEST_CASE("Terrain: a character standing on a hillside stays where it stands")
{
    TestScene test;
    const Geometry::Heightmap hills = Hills();
    test.collision.AddHeightmap(kHills, hills);
    const ECS::Terrain terrain{.heightmap = kHills, .width = kHillsWidth, .highest = kHillsHeight};
    (void)AddGround(test.scene, ECS::Transform{}, terrain);

    // Spread so that some stand on an edge between two triangles.
    constexpr int32_t kCharacters = 40;
    std::vector<ECS::Entity> standing;
    for (int32_t i = 0; i < kCharacters; ++i)
    {
        const double x = -190.0 + 9.5 * i;
        const double z = -120.0 + 6.0 * i;
        standing.push_back(AddCharacter(test.scene, glm::dvec3(x, DrawnHeight(hills, terrain, x, z) + 0.3, z)));
    }
    constexpr int32_t kSettleSteps = 60;
    constexpr int32_t kRestSteps = 300;
    constexpr double kStill = 0.001;
    Step(test.world, kSettleSteps);
    std::vector<glm::dvec3> from;
    for (const ECS::Entity character : standing)
    {
        from.push_back(test.scene.Get<ECS::Transform>(character)->position);
    }
    Step(test.world, kRestSteps);
    for (std::size_t i = 0; i < standing.size(); ++i)
    {
        CAPTURE(i);
        CHECK(glm::length(test.scene.Get<ECS::Transform>(standing[i])->position - from[i]) < kStill);
        CHECK(StateOf(test.scene, standing[i]).ground == Physics::GroundState::OnGround);
    }
}

TEST_CASE("Terrain: an edit to the Terrain changes the ground, and one that changes nothing reads nothing")
{
    TestScene test;
    test.collision.AddHeightmap(kFlat, Flat(0.5f));
    test.collision.AddHeightmap(kRough, Flat(1.f));
    const ECS::Transform turned{.rotation = glm::angleAxis(1.f, glm::vec3(1.f, 0.f, 0.f))};
    const ECS::Entity ground = AddGround(test.scene, turned,
                                         ECS::Terrain{.heightmap = kFlat, .width = 128.f, .highest = 20.f});
    test.world.Reconcile();
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(10.0).epsilon(0.001));
    CHECK(test.collision.heightmapLoads == 1u);

    test.scene.GetMut<ECS::Terrain>(ground)->textureSize = 9.f;
    test.scene.GetMut<Physics::Collider>(ground)->friction = 0.9f;
    test.world.Reconcile();
    CHECK(test.collision.heightmapLoads == 1u);

    test.scene.GetMut<ECS::Terrain>(ground)->highest = 40.f;
    test.world.Reconcile();
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(20.0).epsilon(0.001));

    test.scene.GetMut<ECS::Terrain>(ground)->heightmap = kRough;
    test.world.Reconcile();
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(40.0).epsilon(0.001));

    test.scene.GetMut<ECS::Terrain>(ground)->width = 32.f;
    test.world.Reconcile();
    CHECK(DropRay(test.world, glm::dvec3(15.0, 0.0, 0.5)).has_value());
    CHECK_FALSE(DropRay(test.world, glm::dvec3(17.0, 0.0, 0.5)).has_value());

    test.scene.Remove<ECS::Terrain>(ground);
    test.world.Reconcile();
    CHECK_FALSE(HeightAtMiddle(test.world).has_value());
    CHECK_FALSE(test.world.HasBody(ground));

    REQUIRE(test.scene.Add(ground, ECS::Terrain{.heightmap = kFlat, .width = 128.f, .highest = 20.f}) != nullptr);
    test.world.Reconcile();
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(10.0).epsilon(0.001));
}

TEST_CASE("Terrain: a collider that becomes ground, or stops being it, is placed as the new shape is")
{
    TestScene test;
    test.collision.AddHeightmap(kFlat, Flat(0.5f));
    const ECS::Transform onItsSide{.rotation = glm::angleAxis(glm::half_pi<float>(), glm::vec3(0.f, 0.f, 1.f))};
    const ECS::Entity ground =
        AddGround(test.scene, onItsSide, ECS::Terrain{.heightmap = kFlat, .width = 128.f, .highest = 20.f});
    test.world.Reconcile();
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(10.0).epsilon(0.001));

    // Long in x until it is turned, and then tall.
    Physics::Collider &collider = *test.scene.GetMut<Physics::Collider>(ground);
    collider.shape = Physics::ColliderShape::Box;
    collider.halfExtents = glm::vec3(4.f, 1.f, 1.f);
    test.world.Reconcile();
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(4.0).epsilon(0.001));

    test.scene.GetMut<Physics::Collider>(ground)->shape = Physics::ColliderShape::Terrain;
    test.world.Reconcile();
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(10.0).epsilon(0.001));
}

TEST_CASE("Terrain: ground on or below something that moves is refused, and comes back when it stands still")
{
    TestScene test;
    test.collision.AddHeightmap(kFlat, Flat(0.5f));
    const Tests::LogCapture log;
    const ECS::Terrain terrain{.heightmap = kFlat, .width = 128.f, .highest = 20.f};
    const ECS::Entity ground = AddGround(test.scene, ECS::Transform{}, terrain);
    REQUIRE(test.scene.Add(ground, Physics::RigidBody{}) != nullptr);
    test.world.Reconcile();
    CHECK_FALSE(test.world.HasBody(ground));
    CHECK(log.Mentions("that shape never moves"));

    test.scene.Remove<Physics::RigidBody>(ground);
    test.world.Reconcile();
    CHECK(test.world.HasBody(ground));

    const ECS::Entity mover = AddBody(test.scene, {0.0, 100.0, 0.0}, Box(glm::vec3(0.5f), false));
    REQUIRE(test.scene.Add(ground, ECS::Parent{.parent = mover}) != nullptr);
    Step(test.world);
    CHECK_FALSE(test.world.HasBody(ground));
}

TEST_CASE("Terrain: ground with no heightmap to read is left out, and read for only once")
{
    TestScene test;
    const Tests::LogCapture log;
    const ECS::Entity missing = AddGround(test.scene, ECS::Transform{}, ECS::Terrain{.heightmap = kMissing});
    const ECS::Entity unnamed = AddGround(test.scene, ECS::Transform{}, ECS::Terrain{});
    test.world.Reconcile();
    test.scene.GetMut<ECS::Terrain>(missing)->width = 50.f;
    test.world.Reconcile();
    CHECK_FALSE(test.world.HasBody(missing));
    CHECK_FALSE(test.world.HasBody(unnamed));
    CHECK(test.collision.heightmapLoads == 1u);
    CHECK(log.Mentions("no heightmap"));
}

TEST_CASE("Terrain: a query given a Terrain collider finds nothing, and says why")
{
    TestScene test;
    (void)AddFloor(test.scene);
    test.world.Reconcile();
    const Tests::LogCapture log;
    CHECK_FALSE(test.world.Overlap(GroundCollider(), Physics::Pose{}, ECS::NullEntity).has_value());
    CHECK(log.Mentions("a query was given a Terrain collider"));
}

TEST_CASE("Terrain: the outline follows the ground around a point and no further")
{
    TestScene test;
    const Geometry::Heightmap hills = Hills();
    test.collision.AddHeightmap(kHills, hills);
    const ECS::Terrain terrain{.heightmap = kHills, .width = kHillsWidth, .highest = kHillsHeight};
    const glm::dvec3 middle(900.0, 5.0, -300.0);
    const ECS::Entity ground = AddGround(test.scene, ECS::Transform{.position = middle}, terrain);
    test.world.Reconcile();

    constexpr float kReach = 65.f; // 32 squares of two metres, and one for rounding.
    std::vector<glm::vec3> edges;
    test.world.TerrainEdges(ground, middle + glm::dvec3(60.0, 0.0, -20.0), edges);
    REQUIRE_FALSE(edges.empty());
    float furthest = 0.f;
    double worst = 0.0;
    for (const glm::vec3 &point : edges)
    {
        furthest = std::max({furthest, std::abs(point.x - 60.f), std::abs(point.z + 20.f)});
        worst = std::max(worst, std::abs(static_cast<double>(point.y) -
                                         DrawnHeight(hills, terrain, static_cast<double>(point.x),
                                                     static_cast<double>(point.z))));
    }
    CHECK(furthest > 60.f);
    CHECK(furthest < kReach);
    CHECK(worst < kHeightShare * kHillsBlockRise);

    // Reaching past its edge, and all of it beyond: nothing off the ground.
    test.world.TerrainEdges(ground, middle + glm::dvec3(250.0, 0.0, 0.0), edges);
    CHECK_FALSE(edges.empty());
    const float half = 0.5f * kHillsWidth;
    CHECK(std::ranges::all_of(edges, [half](const glm::vec3 &point) { return point.x <= half; }));
    test.world.TerrainEdges(ground, middle + glm::dvec3(2000.0, 0.0, 0.0), edges);
    CHECK(edges.empty());
    test.world.TerrainEdges(ECS::NullEntity, middle, edges);
    CHECK(edges.empty());

    // An edit waits for the next reconcile: until then the ground is the old one,
    // and asking for its outline builds nothing.
    const uint32_t loads = test.collision.heightmapLoads;
    test.scene.GetMut<ECS::Terrain>(ground)->width = 0.5f * kHillsWidth;
    test.world.TerrainEdges(ground, middle + glm::dvec3(200.0, 0.0, 0.0), edges);
    CHECK_FALSE(edges.empty());
    CHECK(test.collision.heightmapLoads == loads);
    test.world.Reconcile();
    test.world.TerrainEdges(ground, middle + glm::dvec3(200.0, 0.0, 0.0), edges);
    CHECK(edges.empty());
}

TEST_CASE("Terrain: ground built on a worker appears when it is done, and edited ground stays as it was until then")
{
    TestScene test;
    test.collision.AddHeightmap(kFlat, Flat(0.5f));
    HeldWorker first;
    const ECS::Entity ground =
        AddGround(test.scene, ECS::Transform{}, ECS::Terrain{.heightmap = kFlat, .width = 128.f, .highest = 20.f});
    test.world.Reconcile(&first.jobs);
    CHECK_FALSE(HeightAtMiddle(test.world).has_value());
    first.Finish();
    test.world.Reconcile(&first.jobs);
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(10.0).epsilon(0.001));

    HeldWorker second;
    test.scene.GetMut<ECS::Terrain>(ground)->highest = 40.f;
    test.world.Reconcile(&second.jobs);
    test.world.Reconcile(&second.jobs);
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(10.0).epsilon(0.001));
    std::vector<glm::vec3> edges;
    test.world.TerrainEdges(ground, glm::dvec3(0.0), edges);
    CHECK_FALSE(edges.empty());
    second.Finish();
    test.world.Reconcile(&second.jobs);
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(20.0).epsilon(0.001));
    CHECK(test.collision.heightmapLoads == 2u);
}

TEST_CASE("Terrain: a step waits for ground still being built")
{
    TestScene test;
    test.collision.AddHeightmap(kFlat, Flat(0.5f));
    HeldWorker worker;
    (void)AddGround(test.scene, ECS::Transform{}, ECS::Terrain{.heightmap = kFlat, .width = 128.f, .highest = 20.f});
    test.world.Reconcile(&worker.jobs);
    worker.LetGo();
    Step(test.world);
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(10.0).epsilon(0.001));
    CHECK(test.collision.heightmapLoads == 1u);
}

TEST_CASE("Terrain: a heightmap that changed is read again, and nothing else is")
{
    TestScene test;
    test.collision.AddHeightmap(kFlat, Flat(0.5f));
    test.collision.AddHeightmap(kRough, Flat(1.f));
    (void)AddGround(test.scene, ECS::Transform{}, ECS::Terrain{.heightmap = kFlat, .width = 128.f, .highest = 20.f});
    (void)AddGround(test.scene, ECS::Transform{.position = {1000.0, 0.0, 0.0}},
                    ECS::Terrain{.heightmap = kRough, .width = 128.f, .highest = 20.f});
    test.world.Reconcile();
    REQUIRE(test.collision.heightmapLoads == 2u);

    test.collision.AddHeightmap(kFlat, Flat(0.25f));
    test.world.Reconcile();
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(10.0).epsilon(0.001));
    test.world.ReloadCollisionAsset(kFlat);
    test.world.Reconcile();
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(5.0).epsilon(0.001));
    CHECK(test.collision.heightmapLoads == 3u);
}

TEST_CASE("Terrain: a heightmap that could not be read is tried again once its file changed")
{
    TestScene test;
    (void)AddGround(test.scene, ECS::Transform{}, ECS::Terrain{.heightmap = kFlat, .width = 128.f, .highest = 20.f});
    test.world.Reconcile();
    REQUIRE_FALSE(HeightAtMiddle(test.world).has_value());
    test.collision.AddHeightmap(kFlat, Flat(0.5f));
    test.world.ReloadCollisionAsset(kFlat);
    test.world.Reconcile();
    CHECK(HeightAtMiddle(test.world).value_or(-1.0) == doctest::Approx(10.0).epsilon(0.001));
}

TEST_CASE("Terrain: a world that goes while a worker builds its ground waits for it")
{
    TestCollisionSource collision;
    collision.AddHeightmap(kFlat, Flat(0.5f));
    HeldWorker worker;
    std::thread opener;
    {
        ECS::Scene scene;
        Physics::PhysicsWorld world(scene, collision);
        (void)AddGround(scene, ECS::Transform{}, ECS::Terrain{.heightmap = kFlat, .width = 128.f});
        world.Reconcile(&worker.jobs);
        REQUIRE(collision.heightmapLoads == 0u);
        // Let go well after the world has started to go.
        opener = std::thread(
            [&worker]()
            {
                constexpr std::chrono::milliseconds kLate{100};
                std::this_thread::sleep_for(kLate);
                worker.LetGo();
            });
    }
    CHECK(collision.heightmapLoads == 1u);
    opener.join();
}
