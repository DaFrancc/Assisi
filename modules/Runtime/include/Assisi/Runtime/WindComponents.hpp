/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file WindComponents.hpp
/// @brief The level's wind, which the clouds, the water and the trees move with.
///
/// One Wind per level, on any entity; a level without one has still air.
/// Replicable, so a game that changes the wind during play can send it.

#include <Assisi/Core/Reflect/Annotations.hpp>

#include <cstdint>

namespace Assisi::Runtime
{

/// @name The wind a new Wind starts with, and its limit
/// @{
/// A fresh breeze, toward the east.
inline constexpr float kDefaultWindSpeed = 8.f;
inline constexpr float kDefaultWindBearingDegrees = 90.f;
/// The strongest wind anything is built for, in metres per second. Hurricane
/// force begins at about 33.
inline constexpr float kMaxWindSpeed = 40.f;
/// Between open land's 1.66 and a coast's 1.38 to 1.52, measured as the peak
/// three-second gust over the ten-minute average.
inline constexpr float kDefaultGustFactor = 1.5f;
/// A steady wind, with no gusts.
inline constexpr float kSteadyGustFactor = 1.f;
/// Gustier than any measured site's average.
inline constexpr float kMaxGustFactor = 3.f;
/// How far a wind that wanders turns to either side, and its slowest and fastest:
/// around the default speed, and enough to see over a few minutes without the
/// weather seeming to change.
inline constexpr float kDefaultWanderDegrees = 30.f;
inline constexpr float kDefaultWanderMinSpeed = 5.f;
inline constexpr float kDefaultWanderMaxSpeed = 11.f;
/// Half a turn to either side is every bearing.
inline constexpr float kMaxWanderDegrees = 180.f;
/// @}

/// @brief The wind across the whole level.
ACOMP(replicable)
struct Wind
{
    /// Metres per second: the average over ten minutes, 10 m above the ground,
    /// as a forecast gives it. A gale is about twenty. Not read while the wind
    /// wanders: wanderMinSpeed and wanderMaxSpeed say how hard it blows then.
    AFIELD(min = 0, max = 40, radioListen = {source = wanders, value = false, behavior = grey}) float speed = kDefaultWindSpeed;
    /// The compass bearing it blows toward: 0 north, 90 east. A forecast gives
    /// the bearing it blows from, the opposite one.
    AFIELD() float bearingDegrees = kDefaultWindBearingDegrees;
    /// The strongest gusts over the steady speed: 1.5 gusts to half again as
    /// fast, and lulls to half as fast. 1 is a steady wind. The gusts drift
    /// across the level with the wind.
    AFIELD(min = 1, max = 3) float gustFactor = kDefaultGustFactor;

    /// Whether the wind slowly turns and changes in strength by itself, over
    /// minutes, around the bearing above and between the two speeds below. Off,
    /// it blows as set.
    /// Every machine in a session has the same wind at the same moment.
    AFIELD(radioBroadcast) bool wanders = false;
    /// The farthest it turns to either side of the bearing, in degrees.
    AFIELD(min = 0, max = 180, radioListen = {source = wanders, value = true, behavior = grey})
    float wanderDegrees = kDefaultWanderDegrees;
    /// The slowest and the fastest it blows, in metres per second. Gusts go over
    /// and under them by the gust factor, as they do any speed.
    AFIELD(min = 0, max = 40, radioListen = {source = wanders, value = true, behavior = grey})
    float wanderMinSpeed = kDefaultWanderMinSpeed;
    AFIELD(min = 0, max = 40, radioListen = {source = wanders, value = true, behavior = grey})
    float wanderMaxSpeed = kDefaultWanderMaxSpeed;
    /// Which wind of its kind: the same settings with another seed turn and
    /// change at other moments.
    AFIELD(radioListen = {source = wanders, value = true, behavior = grey}) uint32_t wanderSeed = 0;

    bool operator==(const Wind &) const = default;
};

/// @brief The air in a level with no Wind.
inline constexpr Wind kStillAir{.speed = 0.f, .bearingDegrees = 0.f, .gustFactor = kSteadyGustFactor};

} // namespace Assisi::Runtime
