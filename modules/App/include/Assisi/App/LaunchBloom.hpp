/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file LaunchBloom.hpp
/// @brief The flower a launch screen grows into the game's window as: petals
/// that open one after another from behind it, then swell to cover the window,
/// their edges going on over what comes next until they have faded.

#include <Assisi/Math/Color.hpp>
#include <Assisi/Mondrian/DrawList.hpp>

namespace Assisi::App
{

struct BloomColors
{
    Math::Color4<Math::ColorSpace::Srgb> petal;
    Math::Color4<Math::ColorSpace::Srgb> edge;
};

/// The progress at which the last of the edges is gone. The flower has covered
/// the window since 1.
inline constexpr double kBloomEnd = 1.75;

/// @brief Adds the petals to @p list, in the middle of @p window, as they are
/// at @p progress: nothing at 0, and every pixel petal from 1 on.
void DrawPetals(Mondrian::DrawList &list, Mondrian::Extent window, const BloomColors &colors, double progress);

/// @brief Adds the edges of the petals inside the flower, to go over whatever
/// is drawn on the petals. None is left at kBloomEnd.
void DrawPetalLines(Mondrian::DrawList &list, Mondrian::Extent window, const BloomColors &colors, double progress);

/// @brief How large the launch screen is drawn at @p progress, its own size
/// being 1: it draws in for a moment before the first petal opens.
[[nodiscard]] float BloomCardScale(double progress);

/// @brief How much of the launch screen shows at @p progress. None is left at 1.
[[nodiscard]] float BloomCardOpacity(double progress);

} // namespace Assisi::App
