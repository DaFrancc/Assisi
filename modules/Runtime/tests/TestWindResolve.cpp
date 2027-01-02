/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestWindResolve.cpp
/// @brief A level's wind is its one Wind, finite and in range, or still air
/// when it has none; a second Wind is counted, not used.

#include <doctest/doctest.h>

#include <Assisi/ECS/Scene.hpp>
#include <Assisi/Runtime/WindComponents.hpp>
#include <Assisi/Runtime/WindResolve.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

using namespace Assisi;
using Assisi::Runtime::Wind;

namespace
{

Wind Resolved(const Wind &wind)
{
    ECS::Scene scene;
    REQUIRE(scene.Add(scene.Create(), wind) != nullptr);
    return Runtime::ResolveWind(scene).wind;
}

/// A wind that wanders widely, so a jump would show.
Wind Wandering()
{
    return Wind{.bearingDegrees = 90.0f,
                .wanders = true,
                .wanderDegrees = 60.0f,
                .wanderMinSpeed = 5.0f,
                .wanderMaxSpeed = 15.0f,
                .wanderSeed = 3u};
}

/// Long enough that its changes have come round again twice.
constexpr double kHours = 3.0 * 3600.0;
constexpr double kFrameSeconds = 1.0 / 60.0;

/// Seconds between the moments a test looks at, a prime so they fall all over
/// the wind's changes.
constexpr double kStride = 17.0;

/// The most a place kilometres from the origin sees @p wind change in one frame,
/// gusts included, over ten minutes hours into play.
float FastestGust(const Wind &wind)
{
    const glm::dvec2 place(6000.0, -8000.0);
    float most = 0.0f;
    for (double seconds = kHours; seconds < kHours + 600.0; seconds += 1.0)
    {
        const float now = Render::GustSpeed(Runtime::GustsOf(Runtime::WindAt(wind, seconds)), place);
        const float next = Render::GustSpeed(Runtime::GustsOf(Runtime::WindAt(wind, seconds + kFrameSeconds)), place);
        most = std::max(most, std::abs(next - now));
    }
    return most;
}

/// Metres per second along x and z.
glm::dvec2 Velocity(const Wind &wind)
{
    return glm::dvec2(Runtime::TowardOf(wind)) * static_cast<double>(wind.speed);
}

} // namespace

TEST_CASE("A level with no Wind has still air")
{
    const ECS::Scene scene;
    const Runtime::WindResolution resolved = Runtime::ResolveWind(scene);
    CHECK(resolved.count == 0u);
    CHECK(resolved.wind.speed == 0.0f);
}

TEST_CASE("A level's Wind is its wind, wherever it is")
{
    ECS::Scene scene;
    (void)scene.Create();
    REQUIRE(scene.Add(scene.Create(), Wind{.speed = 12.0f, .bearingDegrees = 250.0f}) != nullptr);

    const Runtime::WindResolution resolved = Runtime::ResolveWind(scene);
    CHECK(resolved.count == 1u);
    CHECK(resolved.wind.speed == 12.0f);
    CHECK(resolved.wind.bearingDegrees == 250.0f);
}

TEST_CASE("A Wind out of range is brought into it")
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(Resolved(Wind{.speed = 99.0f}).speed == Runtime::kMaxWindSpeed);
    CHECK(Resolved(Wind{.speed = -3.0f}).speed == 0.0f);
    CHECK(Resolved(Wind{.speed = nan}).speed == 0.0f);
    CHECK(Resolved(Wind{.bearingDegrees = 450.0f}).bearingDegrees == doctest::Approx(90.0f));
    CHECK(Resolved(Wind{.bearingDegrees = nan}).bearingDegrees == 0.0f);
    CHECK(Resolved(Wind{.gustFactor = 0.5f}).gustFactor == Runtime::kSteadyGustFactor);
    CHECK(Resolved(Wind{.gustFactor = 7.0f}).gustFactor == Runtime::kMaxGustFactor);
    CHECK(Resolved(Wind{.gustFactor = nan}).gustFactor == Runtime::kDefaultGustFactor);
    CHECK(Resolved(Wind{.wanderDegrees = 200.0f}).wanderDegrees == Runtime::kMaxWanderDegrees);
    CHECK(Resolved(Wind{.wanderDegrees = nan}).wanderDegrees == Runtime::kDefaultWanderDegrees);
    CHECK(Resolved(Wind{.wanderMinSpeed = -1.0f}).wanderMinSpeed == 0.0f);
    CHECK(Resolved(Wind{.wanderMinSpeed = nan}).wanderMinSpeed == Runtime::kDefaultWanderMinSpeed);
    CHECK(Resolved(Wind{.wanderMaxSpeed = 99.0f}).wanderMaxSpeed == Runtime::kMaxWindSpeed);
    CHECK(Resolved(Wind{.wanderMaxSpeed = nan}).wanderMaxSpeed == Runtime::kDefaultWanderMaxSpeed);
    // The two speeds the wrong way round are the same two speeds.
    const Wind crossed = Resolved(Wind{.wanderMinSpeed = 9.0f, .wanderMaxSpeed = 4.0f});
    CHECK(crossed.wanderMinSpeed == 4.0f);
    CHECK(crossed.wanderMaxSpeed == 9.0f);
}

TEST_CASE("The gusts ride the wind: its direction across the world, its speed and its gust factor")
{
    const Render::Gusts east =
        Runtime::GustsOf(Runtime::WindAt(Wind{.speed = 6.0f, .bearingDegrees = 90.0f, .gustFactor = 1.7f}, 0.0));
    CHECK(east.toward.x == doctest::Approx(1.0f));
    CHECK(east.toward.y == doctest::Approx(0.0f));
    CHECK(east.speed == 6.0f);
    CHECK(east.gustFactor == 1.7f);
    // North is -z.
    const Render::Gusts north = Runtime::GustsOf(Runtime::WindAt(Wind{.bearingDegrees = 0.0f}, 0.0));
    CHECK(north.toward.y == doctest::Approx(-1.0f));
    CHECK(Runtime::GustsOf(Runtime::WindAt(Runtime::kStillAir, 0.0)).speed == 0.0f);
}

TEST_CASE("A second Wind is counted, and the first is the wind")
{
    ECS::Scene scene;
    REQUIRE(scene.Add(scene.Create(), Wind{.speed = 5.0f}) != nullptr);
    REQUIRE(scene.Add(scene.Create(), Wind{.speed = 20.0f}) != nullptr);

    const Runtime::WindResolution resolved = Runtime::ResolveWind(scene);
    CHECK(resolved.count == 2u);
    CHECK(resolved.wind.speed == 5.0f);
}

TEST_CASE("A wind that doesn't wander blows as it is set, and has carried the air its speed times the time")
{
    const Wind set{.speed = 8.0f,
                   .bearingDegrees = 90.0f,
                   .wanderDegrees = 90.0f,
                   .wanderMinSpeed = 1.0f,
                   .wanderMaxSpeed = 30.0f};
    for (const double seconds : {0.0, 12.5, 1.0e6})
    {
        CAPTURE(seconds);
        const Runtime::WindNow wind = Runtime::WindAt(set, seconds);
        CHECK(wind.now == set);
        CHECK(wind.carried.x == doctest::Approx(8.0 * seconds));
        CHECK(wind.carried.y == doctest::Approx(0.0).epsilon(1e-6));
    }
}

TEST_CASE("A wind that wanders turns and changes as far as it is let, and no farther")
{
    const Wind set = Wandering();
    float leftmost = 0.0f;
    float rightmost = 0.0f;
    float weakest = set.wanderMaxSpeed;
    float strongest = set.wanderMinSpeed;
    for (double seconds = 0.0; seconds < kHours; seconds += kStride)
    {
        const Wind now = Runtime::WindAt(set, seconds).now;
        leftmost = std::min(leftmost, now.bearingDegrees - set.bearingDegrees);
        rightmost = std::max(rightmost, now.bearingDegrees - set.bearingDegrees);
        weakest = std::min(weakest, now.speed);
        strongest = std::max(strongest, now.speed);
    }
    CHECK(leftmost >= -set.wanderDegrees);
    CHECK(rightmost <= set.wanderDegrees);
    CHECK(weakest >= set.wanderMinSpeed);
    CHECK(strongest <= set.wanderMaxSpeed);
    // It gets most of the way there each way.
    constexpr float kMost = 0.7f;
    CHECK(leftmost < -kMost * set.wanderDegrees);
    CHECK(rightmost > kMost * set.wanderDegrees);
    CHECK(weakest < std::lerp(set.wanderMaxSpeed, set.wanderMinSpeed, 0.5f + 0.5f * kMost));
    CHECK(strongest > std::lerp(set.wanderMinSpeed, set.wanderMaxSpeed, 0.5f + 0.5f * kMost));

    // Another seed is another wind.
    Wind other = set;
    other.wanderSeed = 4u;
    CHECK(Runtime::WindAt(other, 500.0).now.bearingDegrees != Runtime::WindAt(set, 500.0).now.bearingDegrees);

    // Only the two speeds say how hard it blows, and with one speed for both it
    // only turns.
    Wind stormy = set;
    stormy.speed = 35.0f;
    CHECK(Runtime::WindAt(stormy, 500.0).now.speed == Runtime::WindAt(set, 500.0).now.speed);
    Wind turning = set;
    turning.wanderMaxSpeed = turning.wanderMinSpeed;
    CHECK(Runtime::WindAt(turning, 500.0).now.speed == turning.wanderMinSpeed);
}

TEST_CASE("A wind that wanders never jumps, and carries the air at the speed it blows")
{
    // The frame around every second of three hours, past where its changes come
    // round again. They all start and end on a whole second.
    const Wind set = Wandering();
    constexpr float kMostTurn = 0.05f;   // degrees in one frame
    constexpr float kMostChange = 0.01f; // metres per second in one frame
    constexpr double kStray = 0.002;     // metres in one frame
    float turned = 0.0f;
    float changed = 0.0f;
    double strayed = 0.0;
    for (double seconds = 1.0; seconds < kHours; seconds += 1.0)
    {
        const Runtime::WindNow before = Runtime::WindAt(set, seconds - 0.5 * kFrameSeconds);
        const Runtime::WindNow wind = Runtime::WindAt(set, seconds + 0.5 * kFrameSeconds);
        turned = std::max(turned, std::abs(wind.now.bearingDegrees - before.now.bearingDegrees));
        changed = std::max(changed, std::abs(wind.now.speed - before.now.speed));
        const glm::dvec2 expected = 0.5 * (Velocity(wind.now) + Velocity(before.now)) * kFrameSeconds;
        strayed = std::max(strayed, glm::length(wind.carried - before.carried - expected));
    }
    CHECK(turned < kMostTurn);
    CHECK(changed < kMostChange);
    CHECK(strayed < kStray);
}

TEST_CASE("Hours into play and far from the origin, a gust moves no faster when the wind wanders")
{
    const Wind set = Wandering();
    // The strongest it wanders to, blowing steadily.
    Wind steady = set;
    steady.wanders = false;
    steady.speed = set.wanderMaxSpeed;
    constexpr float kMargin = 1.5f;
    CHECK(FastestGust(set) < kMargin * FastestGust(steady));
}

TEST_CASE("What adds up its own drift moves only by what the wind blew since, whatever it was set to before")
{
    const Runtime::WindNow wind = Runtime::WindAt(Wandering(), kHours);
    CHECK(glm::length(Runtime::CarriedSince(wind, kHours)) == 0.0);
    const glm::dvec2 frame = Runtime::CarriedSince(wind, kHours - kFrameSeconds);
    CHECK(glm::length(frame) == doctest::Approx(static_cast<double>(wind.now.speed) * kFrameSeconds).epsilon(0.01));
    CHECK(glm::length(Runtime::CarriedSince(wind, 0.0) - wind.carried) == 0.0);
}
