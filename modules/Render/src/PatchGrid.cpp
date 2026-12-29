/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/PatchGrid.hpp>

#include <algorithm>
#include <cmath>

namespace Assisi::Render
{

double DistanceToSquare(const PatchWalk &walk, const PatchSquare &square)
{
    const double dx =
        std::max({square.corner.x - walk.camera.x, 0.0, walk.camera.x - (square.corner.x + square.side)});
    const double dz =
        std::max({square.corner.y - walk.camera.y, 0.0, walk.camera.y - (square.corner.y + square.side)});
    return std::sqrt(dx * dx + dz * dz + walk.height * walk.height);
}

float PatchMorph(float distance, float range)
{
    const float start = range * kPatchMorphStart;
    return std::clamp((distance - start) / (range - start), 0.0f, 1.0f);
}

} // namespace Assisi::Render
