/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file PatchGrid.hpp
/// @brief A wide surface drawn as one square patch of grid, many times at
/// doubling sizes, finest around the camera: what water and terrain share.
///
/// Which patches are drawn is a quadtree walk on the CPU each frame. A square is
/// split into its four children while the camera is nearer it than its
/// children's range, so the levels fall away in rings with distance and two
/// neighbours never differ by more than one. Near the outer edge of its range a
/// patch's odd vertices slide onto their even neighbours, so at the boundary it
/// has the same vertices as the coarser patch beside it and no crack opens.
/// That is Strugar's continuous distance-dependent level of detail (CDLOD,
/// 2010).
///
/// Distance is measured across the grid and up to one height for the whole
/// surface, never to the surface's own height at a point. Every bound below
/// rests on that: a square's children are then never further from it than its
/// own diagonal, however steep the ground.
///
/// patch_grid.glsl holds the same constants and the same blend.

#include <Assisi/Math/GLM.hpp>

#include <concepts>
#include <cstdint>
#include <initializer_list>

namespace Assisi::Render
{

/// @brief Quads along each side of the patch.
inline constexpr uint32_t kPatchQuads = 32u;

/// @brief A level is drawn out to this many of its own squares' sides from the
/// camera, or further, never less.
///
/// Where a patch meets a coarser one, the coarser must not have begun to blend.
/// That edge lies on the finer patch's parent, which is within one parent
/// diagonal (2√2 sides) of the range that split it, so the range r must satisfy
/// r + 2√2·side ≤ kPatchMorphStart·2r. This is the smallest round number that
/// does, which keeps the patch count, about thirty a level, down.
inline constexpr float kPatchRangeScale = 3.75f;

/// @brief A patch starts blending toward the coarser level at this share of
/// its range, and is wholly the coarser level at the range itself.
inline constexpr float kPatchMorphStart = 0.9f;

/// @brief A square of the grid, in the grid's own units.
struct PatchSquare
{
    /// The corner nearest negative x and z.
    glm::dvec2 corner{0.0};
    double side = 0.0;
    uint32_t level = 0u;
};

/// @brief What one frame's walk is measured from, in the grid's own units.
struct PatchWalk
{
    glm::dvec2 camera{0.0};
    /// How far the camera is above or below the surface.
    double height = 0.0;
    /// Nothing further than this is drawn.
    double drawDistance = 0.0;
    /// How many of its sides away a level is drawn: kPatchRangeScale or more.
    double rangeScale = static_cast<double>(kPatchRangeScale);
};

/// @brief The distance from the camera to the nearest point of @p square.
[[nodiscard]] double DistanceToSquare(const PatchWalk &walk, const PatchSquare &square);

/// @brief How far a vertex @p distance from the camera, in a patch drawn out to
/// @p range, has blended toward the next level: 0 not at all, 1 wholly.
[[nodiscard]] float PatchMorph(float distance, float range);

/// @brief Calls @p emit with every square below and including @p square to draw
/// one patch over, leaving out those @p drawn refuses.
///
/// @p drawn is asked before a square is split, so refusing one refuses all of
/// it.
template <std::predicate<const PatchSquare &> Drawn, std::invocable<const PatchSquare &> Emit>
void WalkPatches(const PatchWalk &walk, const PatchSquare &square, const Drawn &drawn, const Emit &emit)
{
    const double distance = DistanceToSquare(walk, square);
    if (distance >= walk.drawDistance || !drawn(square))
    {
        return;
    }
    const double half = square.side * 0.5;
    if (square.level == 0u || distance >= walk.rangeScale * half)
    {
        emit(square);
        return;
    }
    for (const glm::dvec2 offset : {glm::dvec2(0.0), glm::dvec2(half, 0.0), glm::dvec2(0.0, half), glm::dvec2(half)})
    {
        WalkPatches(walk, PatchSquare{.corner = square.corner + offset, .side = half, .level = square.level - 1u}, drawn,
                    emit);
    }
}

} // namespace Assisi::Render
