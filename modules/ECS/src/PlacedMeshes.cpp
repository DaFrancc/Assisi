/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/ECS/PlacedMeshes.hpp>

#include <algorithm>

namespace Assisi::ECS
{

bool HidePlaced(PlacedMeshes &placed, uint32_t number)
{
    if (IsPlacedHidden(placed, number))
    {
        return false;
    }
    placed.hidden.push_back(number);
    return true;
}

bool ShowPlaced(PlacedMeshes &placed, uint32_t number)
{
    return std::erase(placed.hidden, number) > 0u;
}

bool IsPlacedHidden(const PlacedMeshes &placed, uint32_t number)
{
    return std::ranges::find(placed.hidden, number) != placed.hidden.end();
}

} // namespace Assisi::ECS
