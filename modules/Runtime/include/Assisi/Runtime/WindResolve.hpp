/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file WindResolve.hpp
/// @brief Which wind a scene has, and how it blows at a moment.

#include <Assisi/ECS/SceneFwd.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Gusts.hpp>
#include <Assisi/Runtime/WindComponents.hpp>

#include <cstdint>

namespace Assisi::Runtime
{

/// @brief What ResolveWind found.
struct WindResolution
{
    /// Finite and in range. Still air when the scene has no Wind.
    Wind wind = kStillAir;
    /// How many Winds the scene has. Past one, the first found is the wind.
    std::uint32_t count = 0;
};

/// @brief The scene's wind as it is set: its first Wind, or still air. The speed
/// of one that wanders is the middle of the two it blows between.
[[nodiscard]] WindResolution ResolveWind(const ECS::Scene &scene);

/// @brief The level's wind at one moment.
struct WindNow
{
    /// How far it has carried the air since time zero, in metres along x and z.
    /// What drifts with the wind is placed by this, never by the speed times the
    /// time, which jumps when the speed changes.
    glm::dvec2 carried{0.0};
    /// The moment, in seconds on the shared clock.
    double seconds = 0.0;
    /// The speed and bearing it blows at.
    Wind now = kStillAir;
    /// The wind as it is set, which `now` wanders around, as ResolveWind gives it.
    Wind set = kStillAir;
};

/// @brief How @p wind blows at @p seconds on the shared clock.
///
/// Nothing is remembered from call to call: it depends on the two arguments
/// alone, so every machine that shares the clock gets the same wind, one that
/// joined late included. Both the wind and how far it has carried the air change
/// without a jump as the time passes.
[[nodiscard]] WindNow WindAt(const Wind &wind, double seconds);

/// @brief How far @p wind, blowing as it is set now, carried the air from
/// @p since to its own moment, in metres along x and z: what moves something
/// that adds up its own drift, so setting another wind never moves it.
[[nodiscard]] glm::dvec2 CarriedSince(const WindNow &wind, double since);

/// @brief Which way @p wind blows across the world, along x and z: a unit
/// vector.
[[nodiscard]] glm::vec2 TowardOf(const Wind &wind);

/// @brief The gusts @p wind carries.
[[nodiscard]] Render::Gusts GustsOf(const WindNow &wind);

} // namespace Assisi::Runtime
