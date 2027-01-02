/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file PlacedMeshes.hpp
/// @brief Many copies of a few models, where a placement list says.
///
/// Beside Terrain for the same reason: Runtime draws the copies, and whatever
/// makes them solid links ECS and not Runtime.

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/AssetPath.hpp>
#include <Assisi/Core/Bitmask.hpp>
#include <Assisi/Core/InternedString.hpp>
#include <Assisi/Core/Reflect/Annotations.hpp>

#include <cstdint>
#include <vector>

namespace Assisi::ECS
{

/// @brief How the copies of one kind are drawn. All are on unless turned off.
AENUM()
enum class PlacedModelOption : std::uint8_t
{
    CastsShadows,
    Impostor, ///< Far off, a copy is a flat picture of the model, which costs far less.
    Count_,
};

/// @brief The model that stands wherever the list says one kind does.
ASTRUCT()
struct PlacedModel
{
    /// The blueprint App::SwapPlaced puts in a copy's place. Empty for a kind
    /// that only ever stands there.
    AFIELD() Assisi::Core::AssetPath blueprint{};
    /// As the placement list spells it.
    AFIELD() Assisi::Core::InternedString kind{};
    AFIELD() Assisi::Core::AssetId mesh{};
    /// The model whose collision makes the copies solid, where the entity has a
    /// Collider of the Placed shape. The mesh itself, or a simpler model. None
    /// leaves the kind not solid.
    AFIELD() Assisi::Core::AssetId collisionAsset{};
    /// How far the wind moves the copies, if the model says how its vertices
    /// move: 1 as far as its author meant, 0 not at all.
    AFIELD(min = 0, max = 4) float sway = 1.f;
    AFIELD()
    Assisi::Core::Bitmask<PlacedModelOption, std::uint8_t> options =
        Assisi::Core::Bitmask<PlacedModelOption, std::uint8_t>::All();

    friend bool operator==(const PlacedModel &, const PlacedModel &) = default;
};

/// @brief Draws every copy a placement list holds, measured from its entity.
/// The entity's rotation and scale do nothing.
///
/// The copies are not entities. Each is known by its number, its row in the
/// list's file counted from 0, which is the same on every machine and in every
/// run.
ACOMP(replicable)
struct PlacedMeshes
{
    /// A file of the placement list kind.
    AFIELD() Assisi::Core::AssetId list{};
    /// A kind with no model here draws nothing.
    AFIELD() std::vector<Assisi::ECS::PlacedModel> models{};
    /// The numbers of the copies that are not there, in any order.
    AFIELD() std::vector<uint32_t> hidden{};

    friend bool operator==(const PlacedMeshes &, const PlacedMeshes &) = default;
};

/// @brief Take copy @p number away.
/// @return whether it was there.
bool HidePlaced(PlacedMeshes &placed, uint32_t number);

/// @brief Put copy @p number back.
/// @return whether it was away.
bool ShowPlaced(PlacedMeshes &placed, uint32_t number);

[[nodiscard]] bool IsPlacedHidden(const PlacedMeshes &placed, uint32_t number);

} // namespace Assisi::ECS
