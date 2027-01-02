/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestBlueprintVerbs.cpp
/// @brief Spawn, destroy, prune, explode — and the properties that make them
/// safe to hand to a game.
///
/// The one worth stating: **"the members of instance 7" is a query**, computed
/// when asked and discarded. Every case here is really a test of that — a member
/// destroyed on its own simply is not found next time, a pruned entity keeps
/// living and stops being reachable, and a loose neighbour is never touched
/// because it was never in the answer.

#include <doctest/doctest.h>

#include <ostream>

#include <cstdint>
#include <filesystem>
#include <expected>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include <Assisi/App/BlueprintVerbs.hpp>
#include <Assisi/App/World.hpp>
#include <Assisi/Core/AssetSystem.hpp>
#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/InternedString.hpp>
#include <Assisi/ECS/BlueprintMember.hpp>
#include <Assisi/ECS/PlacedMeshes.hpp>
#include <Assisi/Geometry/PlacementList.hpp>
#include <Assisi/Physics/CollisionSource.hpp>
#include <Assisi/Physics/PhysicsComponents.hpp>
#include <Assisi/Runtime/Blueprint.hpp>

using namespace Assisi;

namespace
{

std::filesystem::path FreshRoot(const std::string &name)
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("assisi_bpv_" + name);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root);
    REQUIRE(Core::AssetSystem::SetRoot(root).has_value());
    Runtime::ClearBlueprintCache();
    return root;
}

void Write(const std::filesystem::path &root, const std::string &name, const nlohmann::json &doc)
{
    std::ofstream out(root / name, std::ios::binary);
    out << doc.dump(2);
    REQUIRE(out.good());
}

/// A body with a physics body, and a wheel parented to it.
nlohmann::json CarFile()
{
    return {{"version", 2},
        {"entities",
         nlohmann::json::array(
             {{{"name", "body"},
                 {"components",
                  {{"Transform",
                      {{"position", {0.f, 0.f, 0.f}}, {"rotation", {1.f, 0.f, 0.f, 0.f}}, {"scale", {1.f, 1.f, 1.f}}}},
                      {"Collider", nlohmann::json::object()}}}},
                 {{"name", "wheel_fl"},
                     {"components",
                      {{"Transform",
                          {{"position", {1.f, 0.f, 0.f}}, {"rotation", {1.f, 0.f, 0.f, 0.f}}, {"scale", {1.f, 1.f, 1.f}}}},
                          {"Parent", {{"parent", "body"}}}}}}})}};
}

/// A character with a camera parented to it — the shape a player blueprint has.
///
/// Named `walker`, not `player`: a case-insensitive filesystem would have a
/// fixture called `player.abp` collide with the real `Player.abp` asset, and the
/// failure would land on Windows only.
nlohmann::json WalkerFile()
{
    return {{"version", 2},
        {"entities",
         nlohmann::json::array(
             {{{"name", "walker"},
                 {"components",
                  {{"Transform",
                      {{"position", {0.f, 0.f, 0.f}}, {"rotation", {1.f, 0.f, 0.f, 0.f}}, {"scale", {1.f, 1.f, 1.f}}}},
                      {"Character", nlohmann::json::object()}}}},
                 {{"name", "eye"},
                     {"components",
                      {{"Transform",
                          {{"position", {0.f, 1.5f, 0.f}}, {"rotation", {1.f, 0.f, 0.f, 0.f}}, {"scale", {1.f, 1.f, 1.f}}}},
                          {"Parent", {{"parent", "walker"}}}}}}})}};
}

int32_t TaggedCount(ECS::Scene &scene, ECS::InstanceId instanceId)
{
    int32_t count = 0;
    for (auto [entity, tag] : scene.Query<ECS::BlueprintMember>())
    {
        if (tag.instanceId == instanceId)
            ++count;
    }
    return count;
}

/// The copies of the forest below, by number.
enum class Copy : uint32_t
{
    Pine,
    Stake, ///< Of a kind that turns into nothing.
    Oak,   ///< Of a kind whose blueprint does not exist.
    Bush,  ///< Not solid.
    Count_,
};

constexpr uint32_t Number(Copy copy)
{
    return static_cast<uint32_t>(copy);
}

const Core::AssetId kForestList = Core::DerivedAssetId("placements/forest.aplc");
const Core::AssetId kTrunk = Core::DerivedAssetId("models/trunk.gltf");

/// A trunk 1 m across and 10 m high, standing on its origin.
constexpr float kTrunkHalf = 0.5f;
constexpr float kTrunkHeight = 10.f;

/// Where the forest's entity is, and how its pine stands in it.
constexpr glm::dvec3 kForestOrigin{1000.0, 20.0, -500.0};
constexpr glm::vec3 kPinePlace{5.f, 1.f, 3.f};
constexpr float kPineSize = 2.f;

/// Each copy is of a kind of its own.
Geometry::Placement Standing(Copy copy, glm::vec3 place)
{
    return Geometry::Placement{.position = place, .kind = Number(copy)};
}

ECS::PlacedModel KindOf(const char *name, const char *blueprint, Core::AssetId solid)
{
    return ECS::PlacedModel{
        .blueprint = Core::AssetPath(blueprint), .kind = Core::InternedString(name), .collisionAsset = solid};
}

/// A list of one copy of each kind above, and the trunk they share.
class ForestSource final : public Physics::CollisionSource
{
  public:
    std::optional<Geometry::CollisionModel> Load(Core::AssetId id) const override
    {
        if (id != kTrunk)
        {
            return std::nullopt;
        }
        Geometry::CollisionModel trunk;
        for (const float y : {0.f, kTrunkHeight})
        {
            for (const float x : {-kTrunkHalf, kTrunkHalf})
            {
                trunk.positions.emplace_back(x, y, -kTrunkHalf);
                trunk.positions.emplace_back(x, y, kTrunkHalf);
            }
        }
        return trunk;
    }

    std::optional<Geometry::Heightmap> LoadHeightmap(Core::AssetId) const override { return std::nullopt; }

    std::optional<Geometry::PlacementList> LoadPlacementList(Core::AssetId) const override
    {
        Geometry::Placement pine = Standing(Copy::Pine, kPinePlace);
        pine.rotation = glm::angleAxis(1.f, glm::vec3(0.f, 1.f, 0.f));
        pine.size = kPineSize;
        std::expected<Geometry::PlacementList, Core::AssetError> list = Geometry::MakePlacementList(
            {"pine", "stake", "oak", "bush"},
            {pine, Standing(Copy::Stake, {20.f, 0.f, 0.f}), Standing(Copy::Oak, {30.f, 0.f, 0.f}),
             Standing(Copy::Bush, {40.f, 0.f, 0.f})});
        REQUIRE(list.has_value());
        return *std::move(list);
    }
};

/// A world with the forest in it, built, and the blueprint its pines turn into.
struct ForestWorld
{
    ForestWorld()
    {
        const std::filesystem::path root = FreshRoot("swap");
        const nlohmann::json log = {
            {"version", 2},
            {"entities",
             {{{"name", "log"},
               {"components",
                {{"Transform",
                  {{"position", {0.f, 0.f, 0.f}}, {"rotation", {1.f, 0.f, 0.f, 0.f}}, {"scale", {1.f, 1.f, 1.f}}}},
                 {"Collider", {{"shape", "Convex"}, {"collisionAsset", kTrunk.ToString()}}},
                 {"RigidBody", nlohmann::json::object()}}}}}}};
        Write(root, "log.abp", log);

        forest = world.scene.Create();
        REQUIRE(world.scene.Add(forest, ECS::Transform{.position = kForestOrigin}) != nullptr);
        REQUIRE(world.scene.Add(
                    forest, ECS::PlacedMeshes{.list = kForestList,
                                              .models = {KindOf("pine", "log.abp", kTrunk), KindOf("stake", "", kTrunk),
                                                         KindOf("oak", "missing.abp", kTrunk),
                                                         KindOf("bush", "log.abp", Core::AssetId{})}}) != nullptr);
        Physics::Collider solid;
        solid.shape = Physics::ColliderShape::Placed;
        REQUIRE(world.scene.Add(forest, solid) != nullptr);
        world.physics.Reconcile();
    }

    [[nodiscard]] const ECS::PlacedMeshes &Placed() const { return *world.scene.Get<ECS::PlacedMeshes>(forest); }

    ForestSource source;
    App::World world{source};
    ECS::Entity forest;
};

} // namespace

TEST_CASE("Verbs: spawning creates a runnable instance and returns an id worth keeping")
{
    const std::filesystem::path root = FreshRoot("spawn");
    Write(root, "car.abp", CarFile());

    App::World world{Assisi::Physics::NoCollisionAssets()};
    ECS::Transform at;
    at.position = {12.f, 0.f, 0.f};

    const std::optional<ECS::InstanceId> id = App::SpawnBlueprint(world, "car.abp", at);
    REQUIRE(id.has_value());
    CHECK(world.scene.AliveCount() == 2);

    // Placed, and with a live Jolt body once the world reconciles, at the pose the
    // spawn propagated — or a spawned car would have no collision at all.
    const ECS::Entity body = App::FindMember(world, *id, "body");
    REQUIRE(body != ECS::NullEntity);
    world.physics.Reconcile();
    REQUIRE(world.physics.HasBody(body));
    CHECK(world.physics.GetBodyPose(body).position.x == doctest::Approx(12.f));

    // The source check is the whole reason the table exists.
    CHECK(App::FindInstance(world, *id, "car.abp") != nullptr);
    CHECK(App::FindInstance(world, *id, "crate.abp") == nullptr);
    CHECK(App::FindInstance(world, ECS::InstanceId{999}) == nullptr);

    CHECK(App::FindMember(world, *id, "nothing") == ECS::NullEntity);
}

TEST_CASE("Verbs: spawning a blueprint holding a character builds the controller")
{
    // The spawn path used to build rigid bodies and only rigid bodies, so a
    // player blueprint arrived with its descriptor and no controller — present,
    // authored correctly, and unable to move for the rest of the level.
    const std::filesystem::path root = FreshRoot("character");
    Write(root, "walker.abp", WalkerFile());

    App::WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    App::World &world = worlds.Create("Test");

    const std::optional<ECS::InstanceId> id = App::SpawnBlueprint(world, "walker.abp", {});
    REQUIRE(id.has_value());

    ECS::Entity walker = ECS::NullEntity;
    for (auto [entity, descriptor] : world.scene.Query<Physics::Character>())
    {
        (void)descriptor;
        walker = entity;
    }
    REQUIRE(walker != ECS::NullEntity);
    world.physics.Reconcile();

    // The controller's intent came with it, and the entity did not also
    // acquire a rigid body — a character owns one internally, and a second
    // would collide with its own.
    CHECK(world.scene.Get<Physics::CharacterIntent>(walker) != nullptr);
    CHECK(world.scene.Get<Physics::RigidBody>(walker) == nullptr);
    CHECK(world.physics.HasBody(walker));

    // And it is really in the simulation: a ray from above finds it and can name
    // the entity behind it.
    const auto hit = world.physics.CastRay({0.f, 5.f, 0.f}, {0.f, -10.f, 0.f}, {}, ECS::NullEntity);
    REQUIRE(hit.has_value());
    CHECK(hit->entity == walker);
}

TEST_CASE("Verbs: destroying a blueprint holding a character takes the controller with it")
{
    const std::filesystem::path root = FreshRoot("character_destroy");
    Write(root, "walker.abp", WalkerFile());

    App::World world{Assisi::Physics::NoCollisionAssets()};
    const std::optional<ECS::InstanceId> id = App::SpawnBlueprint(world, "walker.abp", {});
    REQUIRE(id.has_value());
    world.physics.Reconcile();

    // The control: the character is there to be hit before the destroy.
    REQUIRE(world.physics.CastRay({0.f, 5.f, 0.f}, {0.f, -10.f, 0.f}, {}, ECS::NullEntity).has_value());

    REQUIRE(App::DestroyInstance(world, *id));
    world.scene.FlushDestroyed();
    world.physics.Reconcile();

    CHECK_FALSE(world.physics.CastRay({0.f, 5.f, 0.f}, {0.f, -10.f, 0.f}, {}, ECS::NullEntity).has_value());
}

TEST_CASE("Verbs: a failed spawn leaves nothing")
{
    const std::filesystem::path root = FreshRoot("failed");
    App::World world{Assisi::Physics::NoCollisionAssets()};
    const ECS::Entity loose = world.scene.Create();
    (void)world.scene.Add(loose, ECS::Transform{});

    CHECK_FALSE(App::SpawnBlueprint(world, "gone.abp", {}).has_value());
    CHECK(world.scene.AliveCount() == 1); // the pre-existing entity, and nothing else
    CHECK(world.instances.Size() == 0);
}

TEST_CASE("Verbs: destroy reaches only tagged members and spares the loose neighbour")
{
    const std::filesystem::path root = FreshRoot("destroy");
    Write(root, "car.abp", CarFile());

    App::World world{Assisi::Physics::NoCollisionAssets()};
    // Dropping a loose entity beside an instance is legal and common — levels hold
    // ordinary entities alongside instances — but it is not a member.
    const ECS::Entity loose = world.scene.Create();
    (void)world.scene.Add(loose, ECS::Transform{});

    const std::optional<ECS::InstanceId> id = App::SpawnBlueprint(world, "car.abp", {});
    REQUIRE(id.has_value());
    CHECK(world.scene.AliveCount() == 3);

    CHECK(App::DestroyInstance(world, *id));
    world.scene.FlushDestroyed();

    CHECK(world.scene.AliveCount() == 1);
    CHECK(world.scene.Get<ECS::Transform>(loose) != nullptr);
    CHECK(App::FindInstance(world, *id) == nullptr);

    // And it is gone rather than half-gone: destroying twice is a clean no-op.
    CHECK_FALSE(App::DestroyInstance(world, *id));
}

TEST_CASE("Verbs: destroy takes the Jolt bodies with it, not just the components")
{
    // Destroying the entities has to take their Jolt bodies too, or the car keeps
    // colliding after every last trace of it has left the scene — invisible to any
    // assertion about entities alone.
    const std::filesystem::path root = FreshRoot("destroy_bodies");
    Write(root, "car.abp", CarFile());

    App::World world{Assisi::Physics::NoCollisionAssets()};

    const std::optional<ECS::InstanceId> id = App::SpawnBlueprint(world, "car.abp", {});
    REQUIRE(id.has_value());

    // The car's body is a static half-metre box at the origin, so a ball dropped
    // down the y axis lands on top of it at about y = 0.75.
    constexpr float kStep = 1.f / 60.f;
    const ECS::Entity probe = world.scene.Create();
    ECS::Transform start;
    start.position = {0.f, 3.f, 0.f};
    (void)world.scene.Add(probe, start);
    Physics::Collider ball{};
    ball.shape  = Physics::ColliderShape::Sphere;
    ball.radius = 0.25f;
    (void)world.scene.Add(probe, ball);
    (void)world.scene.Add(probe, Physics::RigidBody{});

    for (int32_t i = 0; i < 180; ++i)
        world.physics.Update(kStep);

    // The control. Without it the case below would pass on a world where the ball
    // never had anything to land on in the first place.
    REQUIRE(world.physics.GetBodyPose(probe).position.y > 0.f);

    REQUIRE(App::DestroyInstance(world, *id));
    world.scene.FlushDestroyed();

    // Same ball, same drop, nothing left to catch it.
    world.physics.Teleport(probe, Physics::Pose{glm::quat(1.f, 0.f, 0.f, 0.f), {0.f, 3.f, 0.f}});
    for (int32_t i = 0; i < 180; ++i)
        world.physics.Update(kStep);

    CHECK(world.physics.GetBodyPose(probe).position.y < -5.f);
}

TEST_CASE("Verbs: a pruned member lives on, and destroy no longer reaches it")
{
    const std::filesystem::path root = FreshRoot("prune");
    Write(root, "car.abp", CarFile());

    App::World world{Assisi::Physics::NoCollisionAssets()};
    const std::optional<ECS::InstanceId> id = App::SpawnBlueprint(world, "car.abp", {});
    REQUIRE(id.has_value());

    const ECS::Entity wheel = App::FindMember(world, *id, "wheel_fl");
    REQUIRE(wheel != ECS::NullEntity);

    CHECK(App::PruneFromInstance(world, wheel));
    CHECK_FALSE(App::PruneFromInstance(world, wheel)); // already loose

    // Everything about it except the tag is unchanged: it is an ordinary entity
    // now, and a system reading its components cannot tell the difference.
    CHECK(world.scene.Get<ECS::Transform>(wheel) != nullptr);
    CHECK(world.scene.Get<ECS::BlueprintMember>(wheel) == nullptr);
    CHECK(App::FindMember(world, *id, "wheel_fl") == ECS::NullEntity);

    CHECK(App::DestroyInstance(world, *id));
    world.scene.FlushDestroyed();
    CHECK(world.scene.AliveCount() == 1);
    CHECK(world.scene.Get<ECS::Transform>(wheel) != nullptr);
}

TEST_CASE("Verbs: explode ends the instance and destroys nothing")
{
    const std::filesystem::path root = FreshRoot("explode");
    Write(root, "car.abp", CarFile());

    App::World world{Assisi::Physics::NoCollisionAssets()};
    const std::optional<ECS::InstanceId> id = App::SpawnBlueprint(world, "car.abp", {});
    REQUIRE(id.has_value());

    CHECK(App::ExplodeInstance(world, *id));
    CHECK(world.scene.AliveCount() == 2);
    CHECK(TaggedCount(world.scene, *id) == 0);
    CHECK(App::FindInstance(world, *id) == nullptr);

    CHECK_FALSE(App::ExplodeInstance(world, *id));
}

TEST_CASE("Verbs: the id outlives a member's death; the handle does not")
{
    const std::filesystem::path root = FreshRoot("receipts");
    Write(root, "car.abp", CarFile());

    App::World world{Assisi::Physics::NoCollisionAssets()};
    const std::optional<ECS::InstanceId> id = App::SpawnBlueprint(world, "car.abp", {});
    REQUIRE(id.has_value());

    // Destroying one member directly — no blueprint semantics anywhere in the
    // engine's ordinary destroy path.
    const ECS::Entity wheel = App::FindMember(world, *id, "wheel_fl");
    world.scene.Destroy(wheel);
    world.scene.FlushDestroyed();

    // The id still answers, because the members are a query and one of them simply
    // is not found any more. A stored member list would be holding a dead handle.
    CHECK(App::FindInstance(world, *id) != nullptr);
    CHECK(App::FindMember(world, *id, "wheel_fl") == ECS::NullEntity);
    CHECK(App::FindMember(world, *id, "body") != ECS::NullEntity);

    CHECK(App::DestroyInstance(world, *id));
    world.scene.FlushDestroyed();
    CHECK(world.scene.AliveCount() == 0);
}

TEST_CASE("Verbs: two spawns of one file are separate instances")
{
    const std::filesystem::path root = FreshRoot("two");
    Write(root, "car.abp", CarFile());

    App::World world{Assisi::Physics::NoCollisionAssets()};
    const std::optional<ECS::InstanceId> first  = App::SpawnBlueprint(world, "car.abp", {});
    const std::optional<ECS::InstanceId> second = App::SpawnBlueprint(world, "car.abp", {});
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    CHECK(*first != *second);

    CHECK(App::DestroyInstance(world, *first));
    world.scene.FlushDestroyed();

    // The other one is untouched, which is the point of an id rather than a type.
    CHECK(TaggedCount(world.scene, *second) == 2);
    CHECK(App::FindMember(world, *second, "body") != ECS::NullEntity);
}

TEST_CASE("Verbs: a swapped copy is gone and its kind's blueprint stands exactly where it did")
{
    ForestWorld test;
    const std::optional<ECS::InstanceId> id = App::SwapPlaced(test.world, test.forest, Number(Copy::Pine));
    REQUIRE(id.has_value());
    CHECK(App::FindInstance(test.world, *id, "log.abp") != nullptr);
    CHECK(test.Placed().hidden == std::vector<uint32_t>{Number(Copy::Pine)});

    const ECS::Entity log = App::FindMember(test.world, *id, "log");
    const ECS::Transform *place = test.world.scene.Get<ECS::Transform>(log);
    REQUIRE(place != nullptr);
    CHECK(glm::distance(place->position, kForestOrigin + glm::dvec3(kPinePlace)) < 1e-5);
    CHECK(glm::angle(place->rotation) == doctest::Approx(1.f));
    CHECK(place->scale.x == doctest::Approx(kPineSize));

    // Were the two ever solid together, the log would be thrown out of the tree.
    constexpr float kStep = 1.f / 60.f;
    test.world.physics.Update(kStep);
    const glm::vec3 speed = test.world.scene.Get<Physics::BodyState>(log)->linearVelocity;
    CHECK(glm::length(glm::vec2(speed.x, speed.z)) < 1e-3f);

    const glm::dvec3 beside = kForestOrigin + glm::dvec3(kPinePlace) + glm::dvec3(-10.0, 5.0, 0.0);
    const std::optional<Physics::QueryHit> hit =
        test.world.physics.CastRay(beside, glm::vec3(20.f, 0.f, 0.f), Physics::CollisionFilter{}, ECS::NullEntity);
    REQUIRE(hit.has_value());
    CHECK(hit->entity == log);
    CHECK_FALSE(hit->placed.has_value());
}

TEST_CASE("Verbs: a swap that cannot be made changes nothing")
{
    ForestWorld test;
    const std::size_t entities = test.world.scene.AliveCount();
    CHECK_FALSE(App::SwapPlaced(test.world, test.forest, Number(Copy::Stake)).has_value());
    CHECK_FALSE(App::SwapPlaced(test.world, test.forest, Number(Copy::Oak)).has_value());
    CHECK_FALSE(App::SwapPlaced(test.world, test.forest, Number(Copy::Bush)).has_value());
    CHECK_FALSE(App::SwapPlaced(test.world, test.forest, Number(Copy::Count_)).has_value());
    CHECK_FALSE(App::SwapPlaced(test.world, test.world.scene.Create(), 0u).has_value());
    CHECK(test.Placed().hidden.empty());
    CHECK(test.world.scene.AliveCount() == entities + 1u);
}

TEST_CASE("Verbs: a copy is swapped once until it is shown again")
{
    ForestWorld test;
    const std::optional<ECS::InstanceId> first = App::SwapPlaced(test.world, test.forest, Number(Copy::Pine));
    REQUIRE(first.has_value());
    CHECK_FALSE(App::SwapPlaced(test.world, test.forest, Number(Copy::Pine)).has_value());
    test.world.physics.Reconcile();
    CHECK_FALSE(App::SwapPlaced(test.world, test.forest, Number(Copy::Pine)).has_value());

    CHECK(App::DestroyInstance(test.world, *first));
    CHECK(ECS::ShowPlaced(*test.world.scene.GetMut<ECS::PlacedMeshes>(test.forest), Number(Copy::Pine)));
    CHECK(App::SwapPlaced(test.world, test.forest, Number(Copy::Pine)).has_value());
}
