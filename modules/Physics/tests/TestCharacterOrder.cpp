/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestCharacterOrder.cpp
/// @brief Characters step in an order two machines agree on, and a subset of
///        them can be stepped exactly as a whole step steps them.
///
/// Two characters walking into each other end where they do partly because of
/// which one swept first. A host and a client hold the same two under different
/// entity indices, so an order by index has them disagree for as long as the
/// two touch.

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include <Assisi/ECS/Scene.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Physics/PhysicsComponents.hpp>
#include <Assisi/Physics/PhysicsWorld.hpp>

#include "PhysicsTestScene.hpp"

using namespace Assisi;
using Assisi::PhysicsTests::kStep;

namespace
{

/// Steps two characters walk into each other for: long enough to meet and
/// shove for most of a second.
constexpr int32_t kShoveSteps = 90;

/// Steps a character is given to come to rest on the floor.
constexpr int32_t kSettleSteps = 30;

/// How far apart the two start (m), head on.
constexpr float kStartApart = 2.f;

/// How far two runs of the same steps may land apart (m). Both run the same
/// arithmetic in the same order, so only rounding.
constexpr float kSameRunTolerance = 1e-5f;

/// Walking speeds asked of each (m/s): unequal, so one shoves the other back.
constexpr float kLeftSpeed = 3.f;
constexpr float kRightSpeed = 1.f;

/// The order keys the two are given, as a session would by network id.
constexpr std::uint64_t kLeftKey = 1;
constexpr std::uint64_t kRightKey = 2;

struct Pair
{
    ECS::Entity left{ECS::NullEntity};
    ECS::Entity right{ECS::NullEntity};
};

/// Two characters on a floor, made right first when @p rightFirst, so their
/// entity indices are the other way round; each keyed as a session keys them.
Pair MakePair(PhysicsTests::TestScene &test, bool rightFirst)
{
    (void)PhysicsTests::AddFloor(test.scene);
    const glm::vec3 leftFeet{-kStartApart / 2.f, 0.f, 0.f};
    const glm::vec3 rightFeet{kStartApart / 2.f, 0.f, 0.f};
    Pair pair;
    if (rightFirst)
    {
        pair.right = PhysicsTests::AddCharacter(test.scene, glm::dvec3(rightFeet));
        pair.left = PhysicsTests::AddCharacter(test.scene, glm::dvec3(leftFeet));
    }
    else
    {
        pair.left = PhysicsTests::AddCharacter(test.scene, glm::dvec3(leftFeet));
        pair.right = PhysicsTests::AddCharacter(test.scene, glm::dvec3(rightFeet));
    }
    test.world.SetCharacterOrderKey(pair.left, kLeftKey);
    test.world.SetCharacterOrderKey(pair.right, kRightKey);
    test.world.Reconcile();
    PhysicsTests::Step(test.world, kSettleSteps);
    return pair;
}

/// Both walk at each other for one step's intent.
void WalkAtEachOther(PhysicsTests::TestScene &test, const Pair &pair)
{
    PhysicsTests::Drive(test.scene, pair.left, {kLeftSpeed, 0.f, 0.f}, /*jump=*/ false);
    PhysicsTests::Drive(test.scene, pair.right, {-kRightSpeed, 0.f, 0.f}, /*jump=*/ false);
}

glm::vec3 FeetOf(const PhysicsTests::TestScene &test, ECS::Entity character)
{
    return glm::vec3(test.scene.Get<ECS::Transform>(character)->position);
}

/// Characters in the crowd, enough that each touches several others at once.
constexpr std::size_t kCrowd = 7;

/// Steps the crowd walks for: long enough to meet and press for a few seconds.
constexpr int32_t kCrowdSteps = 240;

/// How far from the middle each starts (m), and how much farther than the one
/// before it, so they arrive one after another.
constexpr float kCrowdRadius = 1.5f;
constexpr float kCrowdRadiusStep = 0.13f;

/// The crowd on a floor, around the middle, keyed by place in it. Made from the
/// last to the first when @p lastFirst.
std::array<ECS::Entity, kCrowd> MakeCrowd(PhysicsTests::TestScene &test, bool lastFirst)
{
    (void)PhysicsTests::AddFloor(test.scene);
    std::array<ECS::Entity, kCrowd> crowd{};
    for (std::size_t made = 0; made < kCrowd; ++made)
    {
        const std::size_t place = lastFirst ? kCrowd - 1 - made : made;
        const float angle = glm::two_pi<float>() * static_cast<float>(place) / static_cast<float>(kCrowd);
        const float radius = kCrowdRadius + kCrowdRadiusStep * static_cast<float>(place);
        crowd[place] = PhysicsTests::AddCharacter(
            test.scene, glm::dvec3(radius * std::cos(angle), 0.f, radius * std::sin(angle)));
        test.world.SetCharacterOrderKey(crowd[place], place + 1);
    }
    test.world.Reconcile();
    PhysicsTests::Step(test.world, kSettleSteps);
    return crowd;
}

/// @p character walks at the middle for one step's intent.
void WalkToMiddle(PhysicsTests::TestScene &test, ECS::Entity character)
{
    const glm::vec3 feet = FeetOf(test, character);
    const glm::vec3 away{feet.x, 0.f, feet.z};
    const float distance = glm::length(away);
    const glm::vec3 wish = distance > kSameRunTolerance ? away * (-kLeftSpeed / distance) : glm::vec3(0.f);
    PhysicsTests::Drive(test.scene, character, wish, /*jump=*/ false);
}

} // namespace

TEST_CASE("Two characters shoving each other end alike on machines whose entity indices differ")
{
    PhysicsTests::TestScene host;
    PhysicsTests::TestScene client;
    const Pair onHost = MakePair(host, /*rightFirst=*/ false);
    const Pair onClient = MakePair(client, /*rightFirst=*/ true);
    REQUIRE(onHost.left.index != onClient.left.index);

    for (int32_t i = 0; i < kShoveSteps; ++i)
    {
        WalkAtEachOther(host, onHost);
        WalkAtEachOther(client, onClient);
        host.world.Update(kStep);
        client.world.Update(kStep);
    }

    // They met: neither got where walking alone would have put it.
    CHECK(FeetOf(host, onHost.left).x < FeetOf(host, onHost.right).x);

    CHECK(glm::length(FeetOf(host, onHost.left) - FeetOf(client, onClient.left)) < kSameRunTolerance);
    CHECK(glm::length(FeetOf(host, onHost.right) - FeetOf(client, onClient.right)) < kSameRunTolerance);
}

TEST_CASE("A crowd meeting in one spot ends alike on machines that made its characters in another order")
{
    PhysicsTests::TestScene host;
    PhysicsTests::TestScene client;
    const std::array<ECS::Entity, kCrowd> onHost = MakeCrowd(host, /*lastFirst=*/ false);
    const std::array<ECS::Entity, kCrowd> onClient = MakeCrowd(client, /*lastFirst=*/ true);

    for (int32_t step = 0; step < kCrowdSteps; ++step)
    {
        for (std::size_t i = 0; i < kCrowd; ++i)
        {
            WalkToMiddle(host, onHost[i]);
            WalkToMiddle(client, onClient[i]);
        }
        host.world.Update(kStep);
        client.world.Update(kStep);
    }

    for (std::size_t i = 0; i < kCrowd; ++i)
    {
        CAPTURE(i);
        CHECK(glm::length(FeetOf(host, onHost[i]) - FeetOf(client, onClient[i])) < kSameRunTolerance);
    }
}

TEST_CASE("Stepping only the characters steps them as a whole step does")
{
    // Nothing but the characters moves here, so the rest of a step has nothing
    // to do, and the two must agree exactly; they push each other on the way.
    PhysicsTests::TestScene whole;
    PhysicsTests::TestScene subset;
    const Pair inWhole = MakePair(whole, /*rightFirst=*/ false);
    const Pair inSubset = MakePair(subset, /*rightFirst=*/ false);
    const std::array<ECS::Entity, 2> both{inSubset.right, inSubset.left};

    for (int32_t i = 0; i < kShoveSteps; ++i)
    {
        WalkAtEachOther(whole, inWhole);
        WalkAtEachOther(subset, inSubset);
        whole.world.Update(kStep);
        subset.world.StepCharacters(both, {}, kStep);
    }

    CHECK(glm::length(FeetOf(whole, inWhole.left) - FeetOf(subset, inSubset.left)) < kSameRunTolerance);
    CHECK(glm::length(FeetOf(whole, inWhole.right) - FeetOf(subset, inSubset.right)) < kSameRunTolerance);
}
