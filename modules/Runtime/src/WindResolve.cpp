/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Runtime/WindResolve.hpp>

#include <Assisi/ECS/Scene.hpp>
#include <Assisi/Render/Water.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>

namespace Assisi::Runtime
{
namespace
{

constexpr float kFullTurnDegrees = 360.f;

/// @name How a wind wanders
///
/// Its bearing and its strength each ease from one random value to the next.
/// @{
/// Seconds from one value to the next.
constexpr double kWanderSeconds = 120.0;
/// How many values before they come round again, just over an hour later. The
/// distance carried is summed over them, so this bounds the work.
constexpr uint32_t kWanderValues = 32u;
constexpr double kWanderLoopSeconds = kWanderSeconds * static_cast<double>(kWanderValues);
/// The strength's values fall halfway between the bearing's, so the two don't
/// pause together.
constexpr double kStrengthLead = 0.5;
/// @}

/// @name Summing how far it has carried the air
/// @{
/// Each stretch between two values, of the bearing or the strength, is summed on
/// its own, because the ease is smooth only inside one.
constexpr uint32_t kSpanCount = 2u * kWanderValues;
constexpr double kSpanSeconds = kWanderLoopSeconds / static_cast<double>(kSpanCount);
/// Gauss and Legendre's three points and weights over a stretch from 0 to 1.
constexpr std::array<double, 3> kSumPoints{0.1127016653792583, 0.5, 0.8872983346207417};
constexpr std::array<double, 3> kSumWeights{5.0 / 18.0, 8.0 / 18.0, 5.0 / 18.0};
/// @}

/// Which of the wind's two changes a random value is for. Mixed into its hash,
/// so the two are unrelated.
enum class WanderLane : uint32_t
{
    Bearing,
    Strength,
};

float FiniteOr(float value, float low, float high, float fallback)
{
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

Wind Sanitized(Wind wind)
{
    wind.speed = FiniteOr(wind.speed, kStillAir.speed, kMaxWindSpeed, kStillAir.speed);
    wind.bearingDegrees = std::isfinite(wind.bearingDegrees) ? std::fmod(wind.bearingDegrees, kFullTurnDegrees)
                                                             : kStillAir.bearingDegrees;
    wind.gustFactor = FiniteOr(wind.gustFactor, kSteadyGustFactor, kMaxGustFactor, kDefaultGustFactor);
    wind.wanderDegrees = FiniteOr(wind.wanderDegrees, 0.f, kMaxWanderDegrees, kDefaultWanderDegrees);
    const float oneEnd = FiniteOr(wind.wanderMinSpeed, kStillAir.speed, kMaxWindSpeed, kDefaultWanderMinSpeed);
    const float otherEnd = FiniteOr(wind.wanderMaxSpeed, kStillAir.speed, kMaxWindSpeed, kDefaultWanderMaxSpeed);
    wind.wanderMinSpeed = std::min(oneEnd, otherEnd);
    wind.wanderMaxSpeed = std::max(oneEnd, otherEnd);
    if (wind.wanders)
    {
        wind.speed = std::midpoint(wind.wanderMinSpeed, wind.wanderMaxSpeed);
    }
    return wind;
}

/// Random value @p index of @p lane, from -1 to 1.
double WanderValue(uint32_t seed, WanderLane lane, uint32_t index)
{
    const uint32_t hash = Render::WaterHash(
        seed ^ Render::WaterHash(static_cast<uint32_t>(lane) ^ Render::WaterHash(index % kWanderValues)));
    return 2.0 * static_cast<double>(hash) / static_cast<double>(std::numeric_limits<uint32_t>::max()) - 1.0;
}

/// @p lane's value @p position values into the loop, easing from each to the
/// next.
double WanderAt(uint32_t seed, WanderLane lane, double position)
{
    const double before = std::floor(position);
    const double along = position - before;
    const double eased = along * along * (3.0 - 2.0 * along);
    const uint32_t index = static_cast<uint32_t>(before);
    return std::lerp(WanderValue(seed, lane, index), WanderValue(seed, lane, index + 1u), eased);
}

/// @p set as it blows @p loopSeconds into the loop.
Wind Wandered(const Wind &set, double loopSeconds)
{
    const double position = loopSeconds / kWanderSeconds;
    const float turn = static_cast<float>(WanderAt(set.wanderSeed, WanderLane::Bearing, position));
    const float strength = static_cast<float>(WanderAt(set.wanderSeed, WanderLane::Strength, position + kStrengthLead));
    Wind wind = set;
    wind.bearingDegrees += set.wanderDegrees * turn;
    wind.speed = std::lerp(set.wanderMinSpeed, set.wanderMaxSpeed, 0.5f + 0.5f * strength);
    return wind;
}

/// Metres per second along x and z.
glm::dvec2 VelocityOf(const Wind &wind)
{
    const double bearing = glm::radians(static_cast<double>(wind.bearingDegrees));
    // North is -z and east +x, so a bearing turns from -z toward +x.
    return glm::dvec2(std::sin(bearing), -std::cos(bearing)) * static_cast<double>(wind.speed);
}

/// How far @p set carries the air in the @p length seconds from @p start into
/// the loop, which lie within one stretch.
glm::dvec2 CarriedOver(const Wind &set, double start, double length)
{
    glm::dvec2 sum(0.0);
    for (std::size_t point = 0; point < kSumPoints.size(); ++point)
    {
        sum += kSumWeights[point] * VelocityOf(Wandered(set, start + kSumPoints[point] * length));
    }
    return sum * length;
}

/// How far @p set has carried the air by @p loopSeconds into loop @p loop.
glm::dvec2 WanderCarried(const Wind &set, double loop, double loopSeconds)
{
    glm::dvec2 wholeLoop(0.0);
    glm::dvec2 soFar(0.0);
    for (uint32_t span = 0; span < kSpanCount; ++span)
    {
        const double start = static_cast<double>(span) * kSpanSeconds;
        if (loopSeconds >= start + kSpanSeconds)
        {
            const glm::dvec2 whole = CarriedOver(set, start, kSpanSeconds);
            soFar += whole;
            wholeLoop += whole;
            continue;
        }
        if (loopSeconds > start)
        {
            soFar += CarriedOver(set, start, loopSeconds - start);
        }
        if (loop == 0.0)
        {
            break; // the rest of the loop counts only once it has passed
        }
        wholeLoop += CarriedOver(set, start, kSpanSeconds);
    }
    return loop * wholeLoop + soFar;
}

} // namespace

WindResolution ResolveWind(const ECS::Scene &scene)
{
    WindResolution resolution;
    for (auto [entity, wind] : scene.Query<Wind>())
    {
        (void)entity;
        ++resolution.count;
        if (resolution.count == 1)
        {
            resolution.wind = Sanitized(wind);
        }
    }
    return resolution;
}

WindNow WindAt(const Wind &wind, double seconds)
{
    WindNow result{.seconds = seconds, .set = Sanitized(wind)};
    if (!result.set.wanders)
    {
        result.now = result.set;
        result.carried = VelocityOf(result.set) * seconds;
        return result;
    }
    const double loop = std::floor(seconds / kWanderLoopSeconds);
    const double loopSeconds = seconds - loop * kWanderLoopSeconds;
    result.now = Wandered(result.set, loopSeconds);
    result.carried = WanderCarried(result.set, loop, loopSeconds);
    return result;
}

glm::dvec2 CarriedSince(const WindNow &wind, double since)
{
    return wind.carried - WindAt(wind.set, since).carried;
}

glm::vec2 TowardOf(const Wind &wind)
{
    const float bearing = glm::radians(wind.bearingDegrees);
    return glm::vec2(std::sin(bearing), -std::cos(bearing));
}

Render::Gusts GustsOf(const WindNow &wind)
{
    // They change at the pace of the wind as it is set. At the pace of the wind
    // as it blows, a change of speed late in a session would skip lifetimes.
    return Render::Gusts{.carried = wind.carried,
                         .lifetimes = wind.seconds * Render::GustLifetimesPerSecond(wind.set.speed),
                         .toward = TowardOf(wind.now),
                         .lengthwise = TowardOf(wind.set),
                         .speed = wind.now.speed,
                         .gustFactor = wind.now.gustFactor};
}

} // namespace Assisi::Runtime
