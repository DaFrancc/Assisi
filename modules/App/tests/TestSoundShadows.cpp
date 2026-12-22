/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestSoundShadows.cpp
/// @brief How deep in shadow a sound is behind solid things: what is in its way and
/// what is not, how the shadow deepens with the bend, what that takes from the sound,
/// and how many rays it costs.

#include <Assisi/App/SoundShadows.hpp>
#include <Assisi/Audio/SoundOutput.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/ECS/Transform.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Physics/CollisionSource.hpp>
#include <Assisi/Physics/PhysicsComponents.hpp>
#include <Assisi/Physics/PhysicsWorld.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

using namespace Assisi;

namespace
{

/// The most rays one shadow may take.
constexpr std::int32_t kMostRays = 44;

/// A listener and a sound 40 metres apart at head height, on either side of what a test puts between them.
struct Field
{
    ECS::Scene scene;
    Physics::PhysicsWorld physics{scene, Physics::NoCollisionAssets()};
    glm::dvec3 ear{-20.0, 1.6, 0.0};
    glm::dvec3 sound{20.0, 1.6, 0.0};
    std::int32_t raysCast = 0;

    /// A static box centred on @p at.
    ECS::Entity Block(const glm::dvec3 &at, const glm::vec3 &halfExtents)
    {
        const ECS::Entity entity = scene.Create();
        scene.Add<ECS::Transform>(entity)->position = at;
        Physics::Collider *collider = scene.Add<Physics::Collider>(entity);
        collider->halfExtents = halfExtents;
        physics.Reconcile();
        return entity;
    }

    /// A thin wall across the middle, @p height metres up from the ground.
    ECS::Entity Wall(double height)
    {
        return Block({0.0, 0.5 * height, 0.0}, {0.1f, static_cast<float>(0.5 * height), 50.f});
    }

    float Shadow(ECS::Entity ignore = ECS::NullEntity)
    {
        std::int32_t rays = App::kShadowRaysPerFrame;
        const float shadow = App::MeasureShadow(physics, ear, sound, ignore, rays);
        raysCast = App::kShadowRaysPerFrame - rays;
        return shadow;
    }
};

float Decibels(float gain)
{
    return 20.f * std::log10(gain);
}

} // namespace

TEST_CASE("A sound in the open is in no shadow, and costs one ray")
{
    Field field;
    CHECK(field.Shadow() == 0.f);
    CHECK(field.raysCast == 1);

    // A wall the sound passes over.
    (void)field.Wall(1.5);
    CHECK(field.Shadow() == 0.f);
}

TEST_CASE("The higher a wall, the deeper the shadow behind it, up to a limit")
{
    float last = 0.f;
    for (const double height : {2.0, 3.0, 4.0, 5.0})
    {
        INFO("height " << height);
        Field field;
        (void)field.Wall(height);
        const float shadow = field.Shadow();
        CHECK(shadow > last);
        CHECK(shadow < 1.f);
        CHECK(field.raysCast <= kMostRays);
        last = shadow;
    }
    Field field;
    (void)field.Wall(40.0);
    CHECK(field.Shadow() == 1.f);
    CHECK(field.raysCast <= kMostRays);
}

TEST_CASE("A shadow is as deep as the way over is longer than the direct line")
{
    // 3.4 metres up over 20 either way is 0.574 metres longer. A shadow is as deep
    // as the square root of that over 2.5, the most that counts, to a step of 1/32.
    Field field;
    (void)field.Wall(5.0);
    CHECK(field.Shadow() == doctest::Approx(std::sqrt(0.574f / 2.5f)).epsilon(0.06));
}

TEST_CASE("A sound comes round the side of something tall, in deeper shadow the further behind its edge")
{
    for (const double side : {-1.0, 1.0})
    {
        float last = 0.f;
        for (const double behind : {1.0, 2.0, 3.0, 4.0})
        {
            INFO("side " << side << ", metres behind the edge " << behind);
            // A tall wall that ends that far to one side of the direct line.
            Field field;
            (void)field.Block({0.0, 20.0, side * (behind - 50.0)}, {0.1f, 20.f, 50.f});
            const float shadow = field.Shadow();
            CHECK(shadow > last);
            CHECK(shadow < 1.f);
            CHECK(field.raysCast <= kMostRays);
            last = shadow;
        }
    }
}

TEST_CASE("A tall thing that is narrow hardly muffles, though it is far to go over")
{
    Field field;
    (void)field.Block({0.0, 20.0, 0.0}, {0.5f, 20.f, 0.5f});
    CHECK(Decibels(App::LossOf(field.Shadow()).gain) > -3.f);
}

TEST_CASE("A sound lying behind a bump in the ground still comes round the side of what is in its way")
{
    Field field;
    (void)field.Block({0.0, 20.0, 0.0}, {0.5f, 20.f, 0.5f});
    // Low, but across every level way from the sound.
    (void)field.Block({18.0, 0.0, 0.0}, {0.1f, 0.15f, 50.f});
    field.sound.y = 0.02;
    CHECK(field.Shadow() < 0.5f);
}

TEST_CASE("Two ridges cast one shadow, the same from either side")
{
    Field field;
    (void)field.Block({-12.0, 1.0, 0.0}, {0.1f, 1.f, 50.f});
    (void)field.Block({15.0, 2.0, 0.0}, {0.1f, 2.f, 50.f});
    const float there = field.Shadow();
    std::swap(field.ear, field.sound);
    const float back = field.Shadow();
    CHECK(there == back);

    // Deeper than either's alone would be: it has to clear the higher one from the middle.
    Field one;
    (void)one.Block({15.0, 2.0, 0.0}, {0.1f, 2.f, 50.f});
    CHECK(there > one.Shadow());
}

TEST_CASE("A sound is nearly as loud just behind an edge as just past it")
{
    Field field;
    (void)field.Wall(1.7);
    const float shadow = field.Shadow();
    CHECK(Decibels(App::LossOf(shadow).gain) > -1.f);
}

TEST_CASE("Only what is solid, still and collides with Sound is in a sound's way")
{
    Field field;
    const ECS::Entity wall = field.Wall(40.0);
    REQUIRE(field.Shadow() == 1.f);
    CHECK(field.Shadow(wall) == 0.f);

    Physics::Collider &collider = *field.scene.GetMut<Physics::Collider>(wall);
    SUBCASE("A trunk that opts out")
    {
        collider.collidesWith.Reset(Physics::CollisionChannel::Sound);
    }
    SUBCASE("A trigger")
    {
        collider.channel = Physics::CollisionChannel::Trigger;
    }
    SUBCASE("Something that moves")
    {
        (void)field.scene.Add<Physics::RigidBody>(wall);
    }
    field.physics.Reconcile();
    CHECK(field.Shadow() == 0.f);
}

TEST_CASE("A sound lying on the ground is not in its shadow")
{
    Field field;
    (void)field.Block({0.0, -1.0, 0.0}, {100.f, 1.f, 100.f});
    field.sound.y = 0.0;
    CHECK(field.Shadow() == 0.f);
    // Nor one that has sunk into it a little.
    field.sound.y = -0.005;
    CHECK(field.Shadow() == 0.f);
}

TEST_CASE("A sound shut in, under a floor or right above has a shadow too")
{
    Field cellar;
    (void)cellar.Block({0.0, 0.0, 0.0}, {100.f, 0.1f, 100.f});
    cellar.sound = {0.0, -3.0, 0.0};
    cellar.ear = {0.0, 1.6, 0.0};
    CHECK(cellar.Shadow() == 1.f);

    // The listener standing where the sound is.
    cellar.ear = cellar.sound;
    CHECK(cellar.Shadow() == 0.f);
}

TEST_CASE("With few rays left a shadow is guessed from the direct line, and with none there is none")
{
    Field field;
    (void)field.Wall(3.0);
    std::int32_t rays = 5;
    CHECK(App::MeasureShadow(field.physics, field.ear, field.sound, ECS::NullEntity, rays) == 1.f);
    CHECK(rays == 4);
    rays = 0;
    CHECK(App::MeasureShadow(field.physics, field.ear, field.sound, ECS::NullEntity, rays) == 0.f);
    CHECK(rays == 0);
}

TEST_CASE("The deeper the shadow the quieter and duller a sound, from untouched to a quarter as loud")
{
    CHECK(App::LossOf(0.f).gain == 1.f);
    CHECK(App::LossOf(0.f).cutoff == Audio::kNoCutoff);

    App::ShadowLoss last = App::LossOf(0.f);
    for (const float shadow : {0.05f, 0.2f, 0.5f, 1.f})
    {
        INFO("shadow " << shadow);
        const App::ShadowLoss loss = App::LossOf(shadow);
        CHECK(loss.gain < last.gain);
        CHECK(loss.cutoff < last.cutoff);
        last = loss;
    }
    CHECK(last.gain == doctest::Approx(0.25f));
    CHECK(last.cutoff == doctest::Approx(2'500.f));
}
