/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Terrain.hpp
/// @brief Ground shaped by a heightmap.
///
/// Here rather than beside either of its readers: Runtime draws it and Physics
/// collides with it, and neither links the other.
///
/// Not replicable: ground is level data, which every machine reads from the
/// same file.

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/Reflect/Annotations.hpp>

namespace Assisi::ECS
{

/// @name What ground starts with
/// @{
inline constexpr float kDefaultTerrainWidth = 1000.f;
inline constexpr float kDefaultTerrainHighest = 100.f;
inline constexpr float kDefaultTerrainTextureSize = 4.f;
/// The narrowest a terrain, and the smallest its textures, may be, in metres.
inline constexpr float kMinTerrainLength = 0.01f;
/// @}

/// @brief A square of ground centred on its entity, as high at each point as
/// its heightmap says. The entity's rotation and scale do nothing: ground lies
/// along the world's x and z, with the top of its image to the north.
///
/// Only drawn on its own. A Collider of the Terrain shape on the same entity
/// makes it solid.
ACOMP(tracked)
struct Terrain
{
    /// A file of the heightmap kind. There is no ground without one.
    AFIELD() Assisi::Core::AssetId heightmap{};
    /// What covers the ground.
    AFIELD() Assisi::Core::AssetId material{};
    /// Metres along each side.
    AFIELD(min = 0.01) float width = kDefaultTerrainWidth;
    /// Where black in the image is, in metres above the entity.
    AFIELD() float lowest = 0.f;
    /// Where white in the image is, in metres above the entity.
    AFIELD() float highest = kDefaultTerrainHighest;
    /// Metres the material's textures cover before they repeat.
    AFIELD(min = 0.01) float textureSize = kDefaultTerrainTextureSize;
};

/// @brief How large a Terrain is, once the values no ground can have are made
/// ones it can. Drawing and collision both read it, so they cannot differ.
struct TerrainExtent
{
    /// Metres along each side.
    float width = kDefaultTerrainWidth;
    /// The lowest height, in metres above the entity.
    float lowest = 0.f;
    /// Metres from the lowest height to the highest; never negative.
    float height = kDefaultTerrainHighest;

    friend bool operator==(const TerrainExtent &, const TerrainExtent &) = default;
};

/// @brief @p length, or the shortest allowed when it is shorter or not a number.
[[nodiscard]] float SafeTerrainLength(float length);

[[nodiscard]] TerrainExtent ExtentOf(const Terrain &terrain);

} // namespace Assisi::ECS
