/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/ECS/Terrain.hpp>

#include <Assisi/Math/Float.hpp>

#include <algorithm>

namespace Assisi::ECS
{
namespace
{

float SafeHeight(float height)
{
    return Math::IsFinite(height) ? height : 0.f;
}

} // namespace

float SafeTerrainLength(float length)
{
    return Math::IsFinite(length) ? std::max(length, kMinTerrainLength) : kMinTerrainLength;
}

TerrainExtent ExtentOf(const Terrain &terrain)
{
    const float lowest = SafeHeight(terrain.lowest);
    return TerrainExtent{.width = SafeTerrainLength(terrain.width),
                         .lowest = lowest,
                         .height = std::max(SafeHeight(terrain.highest) - lowest, 0.f)};
}

} // namespace Assisi::ECS
