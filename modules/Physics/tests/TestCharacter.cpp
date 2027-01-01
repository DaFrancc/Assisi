/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestCharacter.cpp
/// @brief The character controller's mechanics: what stops it, what it climbs,
///        what it slides off, and what the rest of the world can see of it.
///
/// These run a real simulation rather than faking a sweep, because the things
/// most likely to be wrong are exactly the things a fake would paper over: which
/// end of the capsule the entity's Transform is at, whether the sweep's filter is
/// the one the descriptor asked for, and whether a character exists at all to a
/// ray or a trigger volume.
///
/// The filter and visibility cases matter more than the geometry ones. A
/// character that stops a centimetre short of a wall is nobody's bug; one that
/// walks through the one wall it was told to respect, or that a bullet passes
/// straight through, is the whole feature not working.

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>

#include <Assisi/ECS/Hierarchy.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/ECS/Transform.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Math/Matrix.hpp>
#include <Assisi/Physics/PhysicsComponents.hpp>
#include <Assisi/Physics/PhysicsWorld.hpp>

#include "PhysicsTestScene.hpp"

using namespace Assisi;
using Assisi::PhysicsTests::kStep;

namespace
{

/// Long enough for a fall of a couple of metres to land and settle.
constexpr int32_t kSettleSteps = 120;

/// A brisk 5 m/s along +x.
constexpr glm::vec3 kWalkForward{5.f, 0.f, 0.f};

/// A box reconciled into @p world at once, so a hit or a contact has something
/// to name before any step runs.
ECS::Entity SpawnBox(ECS::Scene &scene, Physics::PhysicsWorld &world, const glm::dvec3 &at, glm::vec3 halfExtents,
                     Physics::CollisionChannel channel = Physics::CollisionChannel::World)
{
    // A static box, or the always-awake kind of sensor for a trigger.
    const PhysicsTests::BodySpec descriptor =
        PhysicsTests::WithFilter(PhysicsTests::Box(halfExtents, channel != Physics::CollisionChannel::Trigger),
                                 Physics::CollisionFilter{Physics::AllChannels, channel});
    const ECS::Entity entity = PhysicsTests::AddBody(scene, glm::dvec3(at), descriptor);
    world.Reconcile();
    return entity;
}

/// A floor spanning the origin, top surface at y = 0.
ECS::Entity SpawnFloor(ECS::Scene &scene, Physics::PhysicsWorld &world)
{
    return SpawnBox(scene, world, {0.f, -0.5f, 0.f}, {20.f, 0.5f, 20.f});
}

/// A SourceMovement character standing at @p at, with whatever the defaults are
/// unless the caller changed them first, reconciled into @p world at once.
ECS::Entity SpawnCharacter(ECS::Scene &scene, Physics::PhysicsWorld &world, const glm::dvec3 &at,
                           Physics::Character descriptor = {}, Physics::CharacterLocomotion locomotion = {},
                           Physics::SourceMovement movement = {})
{
    const ECS::Entity entity = PhysicsTests::AddCharacter(scene, at, descriptor, locomotion, movement);
    world.Reconcile();
    REQUIRE(world.HasBody(entity));
    return entity;
}

/// Steps the simulation, holding @p move as the character's intent throughout.
void Walk(ECS::Scene &scene, Physics::PhysicsWorld &world, ECS::Entity character, glm::vec3 move, int32_t steps)
{
    for (int32_t i = 0; i < steps; ++i)
    {
        PhysicsTests::Drive(scene, character, move, /*jump=*/ false);
        world.Update(kStep);
    }
}

/// The one character in @p scene, as the writeback has left it. Read
/// through the Transform rather than the simulation because that is what gameplay
/// and the editor see — a writeback that quietly skipped characters would satisfy
/// every other assertion in this file.
glm::dvec3 CharacterPosition(ECS::Scene &scene)
{
    glm::dvec3 position{0.0};
    for (auto [entity, transform, character] : scene.Query<ECS::Transform, Physics::Character>())
    {
        (void)entity;
        (void)character;
        position = transform.position;
    }
    return position;
}

template <typename Vector> bool Finite(const Vector &value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

} // namespace

TEST_CASE("A character dropped above a floor lands on it and reports OnGround")
{
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 2.f, 0.f});
    Walk(scene, world, character, glm::vec3(0.f), kSettleSteps);

    const Physics::CharacterState state = PhysicsTests::StateOf(scene, character);
    CHECK(state.ground == Physics::GroundState::OnGround);

    // It found the floor, and can name it.
    CHECK(scene.Get<ECS::Transform>(state.groundEntity) != nullptr);

    // The Transform is at the feet, so a character standing on a floor whose top
    // is y = 0 sits at y = 0 — not at the middle of its own capsule, which is the
    // mistake a shape centred on its origin produces.
    CHECK(CharacterPosition(scene).y == doctest::Approx(0.f).epsilon(0.05));
}

TEST_CASE("A character walking into a wall stops at it")
{
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    // A wall whose near face is at x = 2.
    (void)SpawnBox(scene, world, {3.f, 1.f, 0.f}, {1.f, 1.f, 5.f});

    Physics::Character descriptor{};
    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.f, 0.f}, descriptor);

    Walk(scene, world, character, kWalkForward, kSettleSteps);

    // Stopped at the face less its own radius, give or take the padding the sweep
    // keeps off geometry.
    const glm::vec3 position = glm::vec3(CharacterPosition(scene));
    CHECK(position.x < 2.f - descriptor.radius + 0.1f);
    CHECK(position.x > 1.f); // it did actually travel
}

TEST_CASE("A character walking into a body locked on several axes stays finite")
{
    // A body held in place and free to turn about one axis, at a rotation a
    // hair off identity, as a gizmo leaves one. One friction axis of its contact
    // with the character came out with an inverse effective mass of a denormal,
    // which the solver divided by: infinity, then NaN in the body's spin, then
    // in the character.
    using Physics::LockedAxis;
    const Core::Bitmask<LockedAxis, std::uint8_t> allLinear =
        Core::Bitmask<LockedAxis, std::uint8_t>::Of(LockedAxis::LinearX).With(LockedAxis::LinearY).With(LockedAxis::LinearZ);
    const Core::Bitmask<LockedAxis, std::uint8_t> locks[] = {
        allLinear.With(LockedAxis::AngularX).With(LockedAxis::AngularY),
        allLinear.With(LockedAxis::AngularX).With(LockedAxis::AngularZ),
        allLinear.With(LockedAxis::AngularY).With(LockedAxis::AngularZ),
    };

    // The pose the level that found it saved.
    const glm::quat nearlyIdentity = glm::normalize(glm::quat(1.f, 1.3363383e-12f, -1.2570522e-20f, 1.6798470e-32f));
    const glm::vec3 nearlyUnit{1.0000386f, 1.0000659f, 1.0000386f};

    // Walked into from the side, and from the front.
    const glm::vec3 starts[] = {{0.f, 0.f, 2.3f}, {-2.f, 0.f, 0.f}};

    for (const Core::Bitmask<LockedAxis, std::uint8_t> lock : locks)
    {
        for (const glm::vec3 start : starts)
        {
            CAPTURE(lock.bits);
            CAPTURE(start.x);
            ECS::Scene scene;
            Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
            (void)SpawnFloor(scene, world);

            // Raised so the character meets it at its own height, as in a level.
            PhysicsTests::BodySpec crate = PhysicsTests::Box({0.5f, 0.5f, 0.5f}, /*isStatic=*/ false);
            crate.rigidBody->lockedAxes = lock;
            crate.rigidBody->mass = 10.f;
            crate.rigidBody->ccd = true;
            const ECS::Entity box = PhysicsTests::AddBody(scene, {0.f, 1.4583f, 0.f}, crate);
            ECS::Transform &pose = *scene.GetMut<ECS::Transform>(box);
            pose.rotation = nearlyIdentity;
            pose.scale = nearlyUnit;

            const ECS::Entity character = SpawnCharacter(scene, world, glm::dvec3(start));
            Walk(scene, world, character, -glm::normalize(start) * glm::length(kWalkForward), kSettleSteps);

            CHECK(Finite(CharacterPosition(scene)));
            CHECK(Finite(world.GetBodyPose(box).position));
            CHECK(Finite(world.GetBodyState(box).angularVelocity));
        }
    }
}

TEST_CASE("A character whose mask excludes World walks through the wall")
{
    // The other half of the rule, and the one a filter bug hides behind: a sweep
    // that ignored the descriptor's mask would pass the case above and fail this.
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);
    (void)SpawnBox(scene, world, {3.f, 1.f, 0.f}, {1.f, 1.f, 5.f});

    Physics::Character descriptor{};
    descriptor.collidesWith = Physics::AllChannels.Without(Physics::CollisionChannel::World);
    Physics::CharacterLocomotion locomotion = PhysicsTests::CustomLocomotion();
    locomotion.gravityScale = 0.f; // nothing left to stand on once World is out

    // With nothing underfoot it moves by the air rules, which hold a straight
    // request to the air cap. Lifted out of the way: this case is about the
    // mask, and needs the character to actually arrive at the wall.
    const Physics::SourceMovement movement{.airWishSpeedCap = 100.f};

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.f, 0.f}, descriptor, locomotion, movement);
    Walk(scene, world, character, kWalkForward, kSettleSteps);

    CHECK(CharacterPosition(scene).x > 4.f); // straight through where the wall is
}

namespace
{

/// A game's own channel for the characters players play, as a game takes one.
constexpr Physics::CollisionChannel kPlayers = Physics::GameChannel(0);

/// Where a character stands for another to walk into.
constexpr glm::vec3 kInTheWay{2.f, 0.f, 0.f};

/// How far past the one in the way a walker has gone when it went through (m).
constexpr float kWalkedThrough = 3.f;

/// A character on @p channel that collides with @p collidesWith, and that
/// nothing pushes: one in the way should block, not be shoved along.
Physics::Character OnChannel(Physics::CollisionChannel channel,
                             Core::Bitmask<Physics::CollisionChannel, std::uint32_t> collidesWith)
{
    Physics::Character descriptor{};
    descriptor.channel = channel;
    descriptor.collidesWith = collidesWith;
    descriptor.options = Physics::AllCharacterOptions.Without(Physics::CharacterOption::Pushable);
    return descriptor;
}

/// Where a walker on @p walker ends after walking at one standing on
/// @p standing.
float WalkInto(const Physics::Character &walker, const Physics::Character &standing)
{
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);
    (void)SpawnCharacter(scene, world, glm::dvec3(kInTheWay), standing);
    const ECS::Entity walking = SpawnCharacter(scene, world, {0.f, 0.f, 0.f}, walker);
    Walk(scene, world, walking, kWalkForward, kSettleSteps);
    return static_cast<float>(scene.Get<ECS::Transform>(walking)->position.x);
}

/// How far counts as shoved rather than nudged by rounding (m).
constexpr float kShoved = 0.1f;

/// Which of two characters steps first in a tick.
enum class FirstToStep : std::uint8_t
{
    Standing,
    Walking,
    Count_
};

/// Where two default characters end when one walks into the other standing in
/// the way, with @p first stepping first in every tick.
struct Meeting
{
    float shoved = 0.f;  ///< How far the standing one was moved (m).
    float reached = 0.f; ///< Where the walking one stopped, along x (m).
};

Meeting WalkIntoStanding(FirstToStep first)
{
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);
    const ECS::Entity standing = SpawnCharacter(scene, world, glm::dvec3(kInTheWay));
    const ECS::Entity walking = SpawnCharacter(scene, world, {0.f, 0.f, 0.f});
    world.SetCharacterOrderKey(standing, first == FirstToStep::Standing ? 0u : 1u);
    world.SetCharacterOrderKey(walking, first == FirstToStep::Walking ? 0u : 1u);
    Walk(scene, world, walking, kWalkForward, kSettleSteps);
    return Meeting{
        .shoved = static_cast<float>(scene.Get<ECS::Transform>(standing)->position.x - static_cast<double>(kInTheWay.x)),
        .reached = static_cast<float>(scene.Get<ECS::Transform>(walking)->position.x)};
}

} // namespace

TEST_CASE("Two characters meet only when each one's channel is in the other's mask")
{
    const Core::Bitmask<Physics::CollisionChannel, std::uint32_t> notPlayers = Physics::AllChannels.Without(kPlayers);
    const Physics::Character player = OnChannel(kPlayers, notPlayers);
    const float blocked = kInTheWay.x - 2.f * player.radius + 0.1f;

    SUBCASE("players whose masks leave out their own channel walk through each other")
    {
        CHECK(WalkInto(player, player) > kWalkedThrough);
    }
    SUBCASE("a player still meets a character on another channel both masks admit")
    {
        const Physics::Character npc = OnChannel(Physics::CollisionChannel::Character, Physics::AllChannels);
        CHECK(WalkInto(player, npc) < blocked);
        CHECK(WalkInto(npc, player) < blocked);
    }
    SUBCASE("one side leaving the other out is enough")
    {
        const Physics::Character admitsAll = OnChannel(kPlayers, Physics::AllChannels);
        CHECK(WalkInto(admitsAll, player) > kWalkedThrough);
        CHECK(WalkInto(player, admitsAll) > kWalkedThrough);
    }
    SUBCASE("characters on the default channel still meet")
    {
        const Physics::Character plain = OnChannel(Physics::CollisionChannel::Character, Physics::AllChannels);
        CHECK(WalkInto(plain, plain) < blocked);
    }
}

TEST_CASE("Two characters block each other, whichever steps first")
{
    const float radius = Physics::Character{}.radius;
    for (const FirstToStep first : {FirstToStep::Standing, FirstToStep::Walking})
    {
        CAPTURE(static_cast<int>(first));
        const Meeting meeting = WalkIntoStanding(first);
        CHECK(std::abs(meeting.shoved) < kShoved);
        CHECK(meeting.reached < kInTheWay.x - 2.f * radius + kShoved);
    }
}

TEST_CASE("A character meeting another off-centre slides around it, and the other does not move")
{
    // Blocked only along the line between them: the rest of its walk carries it
    // round the other's capsule, as round any rounded wall.
    constexpr float kOffCentre = 0.2f;
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);
    const ECS::Entity standing = SpawnCharacter(scene, world, glm::dvec3(kInTheWay));
    const ECS::Entity walking = SpawnCharacter(scene, world, {0.f, 0.f, kOffCentre});
    Walk(scene, world, walking, kWalkForward, kSettleSteps);

    CHECK(scene.Get<ECS::Transform>(walking)->position.x > static_cast<double>(kInTheWay.x + kWalkedThrough));
    CHECK(glm::length(scene.Get<ECS::Transform>(standing)->position - glm::dvec3(kInTheWay)) < static_cast<double>(kShoved));
}

TEST_CASE("A character asked onto one of the engine's other channels is on Character")
{
    // World, Trigger and the query channels each mean something a character is
    // not; a game's own channels are for telling characters apart.
    const Physics::Character onWorld = OnChannel(Physics::CollisionChannel::World, Physics::AllChannels);
    const Physics::Character ignoresCharacters =
        OnChannel(kPlayers, Physics::AllChannels.Without(Physics::CollisionChannel::Character));
    CHECK(WalkInto(ignoresCharacters, onWorld) > kWalkedThrough);
}

TEST_CASE("A ray finds a character and names its entity, and misses once it is removed")
{
    // What the inner body is for. Without one a character is not in the broad
    // phase at all: every cast, every trigger and every other character would pass
    // through it, and CollisionChannel::Character would name nothing that exists.
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.f, 0.f});
    Walk(scene, world, character, glm::vec3(0.f), 10);

    const auto hit = world.CastRay({0.f, 5.f, 0.f}, {0.f, -10.f, 0.f}, {}, ECS::NullEntity);
    REQUIRE(hit.has_value());

    ECS::Entity characterEntity = ECS::NullEntity;
    for (auto [entity, ch] : scene.Query<Physics::Character>())
    {
        (void)ch;
        characterEntity = entity;
    }
    REQUIRE(characterEntity != ECS::NullEntity);
    CHECK(hit->entity == characterEntity);

    scene.Destroy(character);
    scene.FlushDestroyed();
    world.Reconcile();

    // Now the ray reaches past where it was, to the floor.
    const auto afterward = world.CastRay({0.f, 5.f, 0.f}, {0.f, -10.f, 0.f}, {}, ECS::NullEntity);
    REQUIRE(afterward.has_value());
    CHECK(afterward->entity != characterEntity);
}

TEST_CASE("A character crosses a trigger without being stopped, and the trigger reports it")
{
    // Both halves at once, because each alone is satisfiable by the wrong build:
    // a sweep that collided with sensors would stop (and still report), and an
    // inner body missing the Trigger channel would pass through silently.
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    const ECS::Entity trigger =
        SpawnBox(scene, world, {2.f, 1.f, 0.f}, {0.5f, 1.f, 2.f}, Physics::CollisionChannel::Trigger);

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.f, 0.f});

    bool sawCharacterEnterTrigger = false;
    for (int32_t i = 0; i < kSettleSteps; ++i)
    {
        PhysicsTests::Drive(scene, character, kWalkForward, /*jump=*/ false);
        world.Update(kStep);

        for (const Physics::ContactEvent &event : world.ContactEvents())
        {
            if (event.other == trigger && event.sensor)
            {
                sawCharacterEnterTrigger = true;
            }
        }
    }

    CHECK(sawCharacterEnterTrigger);

    // It went past rather than stopping at the volume.
    CHECK(CharacterPosition(scene).x > 3.f);
}

TEST_CASE("A character standing on a static floor still reports a contact with it")
{
    // The case the inner body alone cannot produce: it is kinematic, and a
    // kinematic body resting on a static one generates no Jolt contact at all.
    // The character's own sweep is what sees this, so a build that reported
    // contacts only through the inner body fails here and nowhere else.
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    const ECS::Entity floor = SpawnFloor(scene, world);

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.5f, 0.f});

    bool touchedFloor = false;
    for (int32_t i = 0; i < kSettleSteps; ++i)
    {
        PhysicsTests::Drive(scene, character, glm::vec3(0.f), /*jump=*/ false);
        world.Update(kStep);

        for (const Physics::ContactEvent &event : world.ContactEvents())
        {
            if (event.other == floor)
            {
                touchedFloor = true;
            }
        }
    }

    CHECK(touchedFloor);
}

TEST_CASE("A step within maxStepHeight is climbed, and a taller one is not")
{
    Physics::Character descriptor{};
    descriptor.maxStepHeight = 0.4f;

    const auto climbTo = [&descriptor](float stepHeight)
    {
        ECS::Scene scene;
        Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
        (void)SpawnFloor(scene, world);

        // A block whose top is at stepHeight, starting at x = 1 and running well
        // past where the character can walk in the time below — it has to still
        // be standing on the step at the end, not off the far side of it.
        SpawnBox(scene, world, {31.f, stepHeight * 0.5f, 0.f}, {30.f, stepHeight * 0.5f, 5.f});

        const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.f, 0.f}, descriptor);
        Walk(scene, world, character, kWalkForward, kSettleSteps);

        return CharacterPosition(scene).y;
    };

    // Comfortably under the limit: it steps up and is standing on top.
    CHECK(climbTo(0.3f) == doctest::Approx(0.3f).epsilon(0.15));

    // Well over it: the block is a wall, and the character stays on the floor.
    CHECK(climbTo(0.9f) == doctest::Approx(0.f).epsilon(0.1));
}

TEST_CASE("A slope steeper than maxSlopeDegrees is not walkable")
{
    // Jolt reports a too-steep surface as OnSteepGround rather than OnGround,
    // which is what the movement code branches on: a character there slides
    // instead of walking, and must not be allowed to jump off it.
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    Physics::Character descriptor{};
    descriptor.maxSlopeDegrees = 30.f;

    // A box rolled well past 30 degrees about Z, so its upper face is too steep.
    const ECS::Entity ramp       = scene.Create();
    ECS::Transform   *rampTransform = scene.Add<ECS::Transform>(ramp);
    REQUIRE(rampTransform != nullptr);
    rampTransform->position = {2.f, 0.f, 0.f};
    rampTransform->rotation = glm::angleAxis(glm::radians(60.f), glm::vec3(0.f, 0.f, 1.f));

    Physics::Collider rampCollider{};
    rampCollider.halfExtents = {2.f, 0.5f, 5.f};
    REQUIRE(scene.Add<Physics::Collider>(ramp, rampCollider) != nullptr);
    world.Reconcile();

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.f, 0.f}, descriptor);
    Walk(scene, world, character, kWalkForward, kSettleSteps);

    // It never gets up the face: without the slope limit it would walk up a
    // 60-degree surface as though it were a ramp.
    CHECK(CharacterPosition(scene).y < 1.f);
}

/// How far (m) a character moves in five seconds of standing on ground tilted
/// by @p degrees, once it has walked by @p walk for a moment and let go.
template <typename Movement> double MovedAtRest(float degrees, glm::vec3 walk)
{
    constexpr int32_t kWalkSteps = 60;
    constexpr int32_t kRestSteps = 300;
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    const ECS::Entity ramp = SpawnBox(scene, world, {0.0, 0.0, 0.0}, {60.f, 0.5f, 60.f});
    const glm::quat tilt = glm::angleAxis(glm::radians(degrees), glm::vec3(0.f, 0.f, 1.f));
    scene.GetMut<ECS::Transform>(ramp)->rotation = tilt;
    const ECS::Entity character =
        PhysicsTests::AddCharacter<Movement>(scene, glm::dvec3(tilt * glm::vec3(0.f, 0.7f, 0.f)));
    world.Reconcile();

    Walk(scene, world, character, walk, kWalkSteps);
    Walk(scene, world, character, glm::vec3(0.f), kWalkSteps);
    const glm::dvec3 from = CharacterPosition(scene);
    Walk(scene, world, character, glm::vec3(0.f), kRestSteps);

    const bool standing = PhysicsTests::StateOf(scene, character).ground == Physics::GroundState::OnGround;
    CHECK(standing == (degrees < Physics::Character{}.maxSlopeDegrees));
    return glm::length(CharacterPosition(scene) - from);
}

TEST_CASE_TEMPLATE("A character standing on a slope it can walk on stays put, and slides down a steeper one", Movement,
                   Physics::SourceMovement, Physics::ArcadeMovement)
{
    /// How far standing may move it (m).
    constexpr double kStill = 0.001;
    /// How far it slides at least on ground too steep to stand on (m).
    constexpr double kSlid = 1.0;
    for (const float degrees : {5.f, 15.f, 30.f, 40.f, 49.f})
    {
        CAPTURE(degrees);
        CHECK(MovedAtRest<Movement>(degrees, glm::vec3(0.f)) < kStill);
        CHECK(MovedAtRest<Movement>(degrees, kWalkForward) < kStill);
        CHECK(MovedAtRest<Movement>(degrees, -kWalkForward) < kStill);
        CHECK(MovedAtRest<Movement>(degrees, glm::vec3(0.f, 0.f, 5.f)) < kStill);
    }
    CHECK(MovedAtRest<Movement>(52.f, glm::vec3(0.f)) > kSlid);
}

TEST_CASE("Walking across a slope goes straight across it, and creeping down one goes as fast as asked")
{
    constexpr float kDegrees = 40.f;
    /// Slow enough that gravity keeps the feet pressed on the way down (m/s).
    constexpr float kCreep = 0.1f;
    constexpr int32_t kWalkSteps = 120;
    /// How far it may stray downhill (m), of the ten metres it walks.
    constexpr double kStray = 0.01;
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    const glm::quat tilt = glm::angleAxis(glm::radians(kDegrees), glm::vec3(0.f, 0.f, 1.f));
    scene.GetMut<ECS::Transform>(SpawnBox(scene, world, {0.0, 0.0, 0.0}, {60.f, 0.5f, 60.f}))->rotation = tilt;
    const ECS::Entity character =
        PhysicsTests::AddCharacter<Physics::ArcadeMovement>(scene, glm::dvec3(tilt * glm::vec3(0.f, 0.7f, 0.f)));
    world.Reconcile();
    Walk(scene, world, character, glm::vec3(0.f), kSettleSteps);

    const glm::dvec3 from = CharacterPosition(scene);
    Walk(scene, world, character, glm::vec3(0.f, 0.f, 5.f), kWalkSteps);
    const glm::dvec3 went = CharacterPosition(scene) - from;
    CHECK(went.z > 9.0);
    CHECK(std::abs(went.x) < kStray);
    CHECK(std::abs(went.y) < kStray);

    Walk(scene, world, character, glm::vec3(0.f), kSettleSteps);
    const glm::dvec3 above = CharacterPosition(scene);
    Walk(scene, world, character, glm::vec3(-kCreep, 0.f, 0.f), kWalkSteps);
    const double asked = -static_cast<double>(kCreep * kStep) * kWalkSteps;
    CHECK(CharacterPosition(scene).x - above.x == doctest::Approx(asked).epsilon(0.1));
}

TEST_CASE("A character pressed against a wall falls past it as fast as in the open")
{
    constexpr int32_t kFallSteps = 60;
    constexpr double kApart = 0.001;
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnBox(scene, world, {1.f, 0.f, 0.f}, {0.5f, 40.f, 5.f});
    const ECS::Entity pressed = SpawnCharacter(scene, world, {0.1f, 20.f, 0.f});
    const ECS::Entity free = SpawnCharacter(scene, world, {-10.f, 20.f, 0.f});
    for (int32_t i = 0; i < kFallSteps; ++i)
    {
        PhysicsTests::Drive(scene, pressed, kWalkForward, /*jump=*/false);
        world.Update(kStep);
    }
    const double wallHeight = scene.Get<ECS::Transform>(pressed)->position.y;
    const double openHeight = scene.Get<ECS::Transform>(free)->position.y;
    CHECK(openHeight < 18.0);
    CHECK(std::abs(wallHeight - openHeight) < kApart);
}

TEST_CASE("A sloped platform carries the character standing on it, which stays where it stands")
{
    constexpr float kDegrees = 30.f;
    constexpr int32_t kRideSteps = 180;
    /// How far it may drift from its place on the platform (m).
    constexpr double kDrift = 0.01;
    for (const glm::dvec3 &velocity :
         {glm::dvec3(0.0, -1.0, 0.0), glm::dvec3(0.0, 1.0, 0.0), glm::dvec3(0.0, 1.0, 1.0)})
    {
        CAPTURE(velocity.y);
        CAPTURE(velocity.z);
        ECS::Scene scene;
        Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
        PhysicsTests::BodySpec spec = PhysicsTests::Box({20.f, 0.5f, 20.f}, /*isStatic=*/false);
        spec.rigidBody->motion = Physics::MotionType::Kinematic;
        const ECS::Entity platform = PhysicsTests::AddBody(scene, glm::dvec3(0.0), spec);
        const glm::quat tilt = glm::angleAxis(glm::radians(kDegrees), glm::vec3(0.f, 0.f, 1.f));
        scene.GetMut<ECS::Transform>(platform)->rotation = tilt;
        const ECS::Entity character =
            PhysicsTests::AddCharacter<Physics::ArcadeMovement>(scene, glm::dvec3(tilt * glm::vec3(0.f, 0.7f, 0.f)));
        world.Reconcile();

        glm::dvec3 from{0.0};
        for (int32_t i = 0; i < 2 * kRideSteps; ++i)
        {
            if (i == kRideSteps)
            {
                from = CharacterPosition(scene) - scene.Get<ECS::Transform>(platform)->position;
            }
            scene.GetMut<ECS::Transform>(platform)->position += velocity * static_cast<double>(kStep);
            world.Update(kStep);
        }
        const glm::dvec3 to = CharacterPosition(scene) - scene.Get<ECS::Transform>(platform)->position;
        CHECK(glm::length(to - from) < kDrift);
        CHECK(PhysicsTests::StateOf(scene, character).ground == Physics::GroundState::OnGround);
    }
}

TEST_CASE("A character crouches under a low ceiling and cannot stand until it is clear")
{
    // The whole reason a stance is asked for rather than commanded.
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    Physics::Character descriptor{};
    descriptor.radius           = 0.3f;
    descriptor.halfHeight       = 0.6f;
    descriptor.crouchHalfHeight = 0.1f;

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.f, 0.f}, descriptor);

    // Standing is 2*(0.6+0.3) = 1.8 tall; crouching is 2*(0.1+0.3) = 0.8. A
    // ceiling whose underside is at 1.0 admits only the crouch.
    (void)SpawnBox(scene, world, {0.f, 1.5f, 0.f}, {2.f, 0.5f, 2.f});

    REQUIRE(PhysicsTests::AskStance(scene, world, character, Physics::Stance::Crouching));
    Walk(scene, world, character, glm::vec3(0.f), 10);

    // Asked to stand where it cannot: refused, and the stance is unchanged.
    CHECK_FALSE(PhysicsTests::AskStance(scene, world, character, Physics::Stance::Standing));
    CHECK(PhysicsTests::StateOf(scene, character).stance == Physics::Stance::Crouching);

    // Walk out from under it, then the same request succeeds.
    Walk(scene, world, character, kWalkForward, kSettleSteps);
    CHECK(PhysicsTests::AskStance(scene, world, character, Physics::Stance::Standing));
    CHECK(PhysicsTests::StateOf(scene, character).stance == Physics::Stance::Standing);
}

TEST_CASE("A crouched character is not hit at standing head height")
{
    // The inner body has to be reshaped alongside the sweep shape, or a crouched
    // character is still shot in the head.
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    Physics::Character descriptor{};
    descriptor.radius           = 0.3f;
    descriptor.halfHeight       = 0.6f;
    descriptor.crouchHalfHeight = 0.1f;

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.f, 0.f}, descriptor);
    Walk(scene, world, character, glm::vec3(0.f), 10);

    // Across the standing capsule's upper half, well above the crouched one.
    const glm::dvec3 origin{-3.0, 1.5, 0.0};
    const glm::vec3 sweep{6.f, 0.f, 0.f};

    REQUIRE(world.CastRay(origin, sweep, {}, ECS::NullEntity).has_value());

    REQUIRE(PhysicsTests::AskStance(scene, world, character, Physics::Stance::Crouching));
    Walk(scene, world, character, glm::vec3(0.f), 10);

    CHECK_FALSE(world.CastRay(origin, sweep, {}, ECS::NullEntity).has_value());
}

TEST_CASE("Crouching in the air lifts the feet and leaves the eye where it was")
{
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    Physics::Character descriptor{};
    descriptor.radius = 0.3f;
    descriptor.halfHeight = 0.6f;
    descriptor.crouchHalfHeight = 0.3f;
    Physics::CharacterLocomotion locomotion = PhysicsTests::CustomLocomotion();
    locomotion.jumpSpeed = 8.f; // high enough to stand back up before landing

    // Standing is 1.8 tall and crouching 1.2, so the feet have 0.6 to travel.
    constexpr float kLift = 0.6f;

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.f, 0.f}, descriptor, locomotion);
    Walk(scene, world, character, glm::vec3(0.f), 60);

    PhysicsTests::Drive(scene, character, glm::vec3(0.f), /*jump=*/ true);
    world.Update(kStep);
    Walk(scene, world, character, glm::vec3(0.f), 14);
    REQUIRE(PhysicsTests::StateOf(scene, character).ground == Physics::GroundState::InAir);

    const float feetBefore = static_cast<float>(CharacterPosition(scene).y);
    const float eyeBefore = feetBefore + PhysicsTests::StateOf(scene, character).eyeHeight;
    REQUIRE(feetBefore > kLift);

    REQUIRE(PhysicsTests::AskStance(scene, world, character, Physics::Stance::Crouching));

    // No step in between: the whole change is the stance call's.
    const float feetCrouched = static_cast<float>(CharacterPosition(scene).y);
    CHECK(feetCrouched == doctest::Approx(feetBefore + kLift));
    CHECK(feetCrouched + PhysicsTests::StateOf(scene, character).eyeHeight == doctest::Approx(eyeBefore));

    // With room below, standing puts the feet back.
    REQUIRE(PhysicsTests::AskStance(scene, world, character, Physics::Stance::Standing));
    CHECK(CharacterPosition(scene).y == doctest::Approx(feetBefore));
    CHECK(PhysicsTests::StateOf(scene, character).stance == Physics::Stance::Standing);
}

TEST_CASE("Crouching on the ground leaves the feet where they are")
{
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.f, 0.f});
    Walk(scene, world, character, glm::vec3(0.f), 60);
    const float feetBefore = static_cast<float>(CharacterPosition(scene).y);

    REQUIRE(PhysicsTests::AskStance(scene, world, character, Physics::Stance::Crouching));
    CHECK(CharacterPosition(scene).y == doctest::Approx(feetBefore));
}

TEST_CASE("A character crouched in the air cannot stand while the floor is too close below")
{
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    Physics::CharacterLocomotion locomotion = PhysicsTests::CustomLocomotion();
    locomotion.gravityScale = 0.f; // hangs where it is put

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 2.f, 0.f}, Physics::Character{}, locomotion);
    Walk(scene, world, character, glm::vec3(0.f), 2);
    REQUIRE(PhysicsTests::AskStance(scene, world, character, Physics::Stance::Crouching));

    // Feet 0.2 above the floor: standing would put them 0.4 under it.
    constexpr float kFeetHeight = 0.2f;
    world.Teleport(character, Physics::Pose{glm::quat{1.f, 0.f, 0.f, 0.f}, {0.f, kFeetHeight, 0.f}});
    REQUIRE(PhysicsTests::StateOf(scene, character).ground != Physics::GroundState::OnGround);

    CHECK_FALSE(PhysicsTests::AskStance(scene, world, character, Physics::Stance::Standing));
    CHECK(PhysicsTests::StateOf(scene, character).stance == Physics::Stance::Crouching);

    // Refused means untouched: left lowered, it would be a crouched capsule
    // sunk into the floor. Read after a step, so it is where the simulation
    // has the character and not where it was last drawn.
    Walk(scene, world, character, glm::vec3(0.f), 1);
    CHECK(CharacterPosition(scene).y == doctest::Approx(kFeetHeight));
}

TEST_CASE("A teleported character is somewhere else immediately, not next step")
{
    // A cast made between the teleport and the next Update has to find it at the
    // destination: the inner body is a separate object and does not follow on its
    // own.
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    const ECS::Entity character = SpawnCharacter(scene, world, {0.f, 0.f, 0.f});
    Walk(scene, world, character, glm::vec3(0.f), 10);
    uint64_t tick = ECS::PropagateTransforms(scene, 0);

    // A step that moves it, so it is blending when the teleport lands.
    {
        const ECS::FixedStepScope step(scene);
        Walk(scene, world, character, glm::vec3(1.f, 0.f, 0.f), 1);
    }
    REQUIRE(scene.Get<ECS::Transform>(character)->position.x > 0.f);

    world.Teleport(character, Physics::Pose{glm::quat{1.f, 0.f, 0.f, 0.f}, {10.f, 0.f, 0.f}});

    // Nothing is left standing where it was: the ray reaches the floor instead.
    const auto atOldPlace = world.CastRay({0.f, 5.f, 0.f}, {0.f, -10.f, 0.f}, {}, ECS::NullEntity);
    REQUIRE(atOldPlace.has_value());
    CHECK(atOldPlace->position.y == doctest::Approx(0.f).epsilon(0.05));

    const auto atNewPlace = world.CastRay({10.f, 5.f, 0.f}, {0.f, -10.f, 0.f}, {}, ECS::NullEntity);
    REQUIRE(atNewPlace.has_value());
    CHECK(atNewPlace->position.y > 0.5f); // stopped on the character, above the floor

    // And it is drawn there rather than slid to: even a half-blend reads the
    // destination.
    ECS::SetBlendAlpha(scene, 0.5f);
    tick = ECS::PropagateTransforms(scene, tick);
    CHECK(ECS::WorldPositionOf(*scene.Get<ECS::WorldMatrix>(character)).x == 10.0);
}

TEST_CASE("Two characters walking at each other stop rather than overlapping")
{
    // A character is not in the broad phase, so this only works because each one's
    // sweep meets the other's inner body.
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    Physics::Character descriptor{};
    descriptor.radius = 0.3f;

    const ECS::Entity left  = SpawnCharacter(scene, world, {-2.f, 0.f, 0.f}, descriptor);
    const ECS::Entity right = SpawnCharacter(scene, world, {2.f, 0.f, 0.f}, descriptor);

    for (int32_t i = 0; i < kSettleSteps; ++i)
    {
        PhysicsTests::Drive(scene, left, {1.f, 0.f, 0.f}, /*jump=*/ false);
        PhysicsTests::Drive(scene, right, {-1.f, 0.f, 0.f}, /*jump=*/ false);
        world.Update(kStep);
    }


    std::vector<float> xs;
    for (auto [entity, tc, ch] : scene.Query<ECS::Transform, Physics::Character>())
    {
        (void)entity;
        (void)ch;
        xs.push_back(static_cast<float>(tc.position.x));
    }
    REQUIRE(xs.size() == 2u);

    // Still apart by about their two radii, rather than having walked through one
    // another and swapped sides.
    CHECK(std::abs(xs[0] - xs[1]) > 2.f * descriptor.radius * 0.8f);
}

TEST_CASE("A character stepping down onto another's head stops as far from it as walking up to it does")
{
    // Each keeps a margin of 2 cm around its capsule, so two of them stop 4 cm
    // apart; reaching down for a step has to count both margins too.
    constexpr float kBothMargins = 0.04f;
    constexpr float kMarginTolerance = 0.005f;
    constexpr float kLedgeHalfThickness = 0.1f;
    constexpr float kDrop = 0.2f;

    const Physics::Character tuning;
    const float headHeight = 2.f * (tuning.halfHeight + tuning.radius);
    const float ledgeTop = headHeight + kBothMargins + kDrop;

    PhysicsTests::TestScene test;
    (void)PhysicsTests::AddFloor(test.scene);
    const ECS::Entity below = PhysicsTests::AddCharacter(test.scene, {0.f, 0.f, 0.f});
    (void)PhysicsTests::AddBody(test.scene, {-2.35f, ledgeTop - kLedgeHalfThickness, 0.f},
                                PhysicsTests::Box({2.f, kLedgeHalfThickness, 2.f}, /*isStatic=*/ true));
    const ECS::Entity above = PhysicsTests::AddCharacter(test.scene, {-1.f, ledgeTop, 0.f});

    // Between the middle of the lower one's top cap and that of the upper one's
    // bottom cap, which are spheres.
    const glm::dvec3 capsApart{0.0, -2.0 * static_cast<double>(tuning.halfHeight), 0.0};
    float closest = std::numeric_limits<float>::max();
    for (int32_t i = 0; i < 120; ++i)
    {
        PhysicsTests::Drive(test.scene, above, {2.f, 0.f, 0.f}, /*jump=*/ false);
        test.world.Update(kStep);
        const glm::dvec3 between = test.scene.Get<ECS::Transform>(above)->position -
                                   test.scene.Get<ECS::Transform>(below)->position + capsApart;
        closest = glm::min(closest, static_cast<float>(glm::length(between)) - 2.f * tuning.radius);
    }
    CHECK(glm::abs(closest - kBothMargins) < kMarginTolerance);
}

TEST_CASE("A character descriptor brings the Transform and the Character it needs")
{
    // The descriptor alone is enough to simulate: what it requires arrives with it,
    // so there is no step on which a character lacks the component its intent is
    // read from or the pose it is placed at.
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};

    const ECS::Entity entity = scene.Create();
    REQUIRE(scene.Add<Physics::Character>(entity, Physics::Character{}) != nullptr);
    CHECK(scene.Has<ECS::Transform>(entity));
    CHECK(scene.Has<Physics::Character>(entity));

    world.Reconcile();
    CHECK(world.HasBody(entity));
}

TEST_CASE("A character cannot also carry a Collider or a RigidBody")
{
    // A character already owns a body. Building another would have it collide
    // with its own, so the scene refuses the second rather than leaving physics
    // to pick one.
    ECS::Scene scene;
    const ECS::Entity entity = scene.Create();
    REQUIRE(scene.Add<Physics::Character>(entity, Physics::Character{}) != nullptr);

    CHECK(scene.ConflictOf(entity, Core::Reflect::ComponentIdOf<Physics::Collider>()).has_value());
    CHECK(scene.ConflictOf(entity, Core::Reflect::ComponentIdOf<Physics::RigidBody>()).has_value());
}

TEST_CASE("CharacterIntent drives a character: move at its walk speed, and a jump taken once")
{
    ECS::Scene scene;
    Physics::PhysicsWorld world{scene, Assisi::Physics::NoCollisionAssets()};
    (void)SpawnFloor(scene, world);

    Physics::CharacterLocomotion locomotion = PhysicsTests::CustomLocomotion();
    locomotion.walkSpeed = 4.f;
    const Physics::SourceMovement movement{.groundAcceleration = 1000.f}; // at speed within one step
    const ECS::Entity character =
        SpawnCharacter(scene, world, {0.f, 0.f, 0.f}, Physics::Character{}, locomotion, movement);
    Walk(scene, world, character, glm::vec3(0.f), kSettleSteps);

    scene.GetMut<Physics::CharacterIntent>(character)->move = {1.f, 0.f, 0.f};
    world.Update(kStep);
    CHECK(PhysicsTests::StateOf(scene, character).velocity.x == doctest::Approx(4.f).epsilon(0.05));

    scene.GetMut<Physics::CharacterIntent>(character)->jump = true;
    world.Update(kStep);
    CHECK(PhysicsTests::StateOf(scene, character).velocity.y > 1.f);
    CHECK_FALSE(scene.Get<Physics::CharacterIntent>(character)->jump);
}
