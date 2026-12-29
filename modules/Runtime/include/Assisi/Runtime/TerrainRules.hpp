/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file TerrainRules.hpp
/// @brief A Terrain's materials, areas, borders and paint, as the one list of
/// rules its ground is made from.
///
/// The picks give every number a value; a TerrainChange replaces one. Nothing
/// past this file knows which of the two a number came from.

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/ECS/Terrain.hpp>
#include <Assisi/Geometry/GroundRules.hpp>

#include <span>
#include <vector>

namespace Assisi::Runtime
{

/// @brief A Terrain's rules, and the files they number.
struct TerrainSetup
{
    Geometry::GroundRules rules;
    /// What a rule's material numbers. Never empty.
    std::vector<Core::AssetId> materials;
    /// What a rule's mask numbers.
    std::vector<Core::AssetId> masks;

    /// @brief Whether one material covers all of it, so there is nothing to
    /// work out.
    [[nodiscard]] bool IsPlain() const { return materials.size() == 1u; }
};

/// @brief The value of @p what under the edge pick @p edge, with nothing
/// changed by hand.
[[nodiscard]] float PickedTerrainValue(ECS::TerrainValue what, ECS::TerrainEdge edge);

/// @brief The value of @p what: the last of @p changes to it, or what the picks
/// give.
[[nodiscard]] float TerrainValueOf(ECS::TerrainValue what, ECS::TerrainEdge edge,
                                   std::span<const ECS::TerrainChange> changes);

/// @brief The rules @p terrain's fields ask for.
[[nodiscard]] TerrainSetup TerrainSetupOf(const ECS::Terrain &terrain);

} // namespace Assisi::Runtime
