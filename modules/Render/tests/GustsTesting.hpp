/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file GustsTesting.hpp
/// @brief A steady wind's gusts at a moment, for the tests.

#include <Assisi/Render/Gusts.hpp>

namespace Assisi::Render
{

/// @brief @p gusts after their wind has blown for @p seconds without changing.
inline Gusts After(Gusts gusts, double seconds)
{
    gusts.carried = glm::dvec2(gusts.toward) * static_cast<double>(gusts.speed) * seconds;
    gusts.lifetimes = seconds * GustLifetimesPerSecond(gusts.speed);
    gusts.lengthwise = gusts.toward;
    return gusts;
}

} // namespace Assisi::Render
