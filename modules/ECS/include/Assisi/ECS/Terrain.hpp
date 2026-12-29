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

#include <cstdint>
#include <vector>

namespace Assisi::ECS
{

/// @name What ground starts with
/// @{
inline constexpr float kDefaultTerrainWidth = 1000.f;
inline constexpr float kDefaultTerrainHighest = 100.f;
inline constexpr float kDefaultTerrainTextureSize = 4.f;
inline constexpr float kDefaultTerrainMaterialSpacing = 1.5f;
/// The narrowest a terrain, and the smallest its textures, may be, in metres.
inline constexpr float kMinTerrainLength = 0.01f;
/// @}

/// @brief The steepest ground there is, in degrees.
inline constexpr float kSteepestTerrain = 90.f;
/// @brief A height past any ground's, in metres: where a layer with no limit
/// starts or ends.
inline constexpr float kNoTerrainHeightLimit = 100000.f;

/// @brief How an area turns into the one beside it.
AENUM()
enum class TerrainEdge : uint8_t
{
    Soft, ///< Mixed over several metres, along a ragged line.
    Hard, ///< At once, along a nearly straight line.
    Wide, ///< Slowly, over tens of metres.
    Count_,
};

/// @brief A number the picks set, which a TerrainChange can set instead.
AENUM()
enum class TerrainValue : uint8_t
{
    SteepFrom,  ///< Degrees from level at which the steep material is half of the ground.
    SteepFade,  ///< Degrees over which it takes over.
    EdgeWidth,  ///< Metres an area and the one beside it mix over.
    EdgeWander, ///< Metres the line between them strays to either side.
    Count_,
};

/// @brief One number set by hand. Without one, the number follows the picks.
ASTRUCT()
struct TerrainChange
{
    AFIELD() float value = 0.f;
    AFIELD() Assisi::ECS::TerrainValue what = TerrainValue::SteepFrom;

    friend bool operator==(const TerrainChange &, const TerrainChange &) = default;
};

/// @brief One more material, over the flat and the steep one, where the ground
/// is between two slopes and two heights.
ASTRUCT()
struct TerrainLayer
{
    AFIELD() Assisi::Core::AssetId material{};
    /// Degrees from level.
    AFIELD(min = 0, max = 90) float minSlope = 0.f;
    AFIELD(min = 0, max = 90) float maxSlope = kSteepestTerrain;
    /// Degrees it fades out over at each end.
    AFIELD(min = 0) float slopeFade = 5.f;
    /// Metres above the entity.
    AFIELD() float minHeight = -kNoTerrainHeightLimit;
    AFIELD() float maxHeight = kNoTerrainHeightLimit;
    /// Metres it fades out over at each end.
    AFIELD(min = 0) float heightFade = 10.f;

    friend bool operator==(const TerrainLayer &, const TerrainLayer &) = default;
};

/// @brief What covers one area of the area map.
///
/// With neither material it is covered as the rest of the map is.
ASTRUCT()
struct TerrainArea
{
    AFIELD() Assisi::Core::AssetId flatMaterial{};
    /// None makes slopes as flat ground is.
    AFIELD() Assisi::Core::AssetId steepMaterial{};
    /// Each over the ones before it.
    AFIELD() std::vector<Assisi::ECS::TerrainLayer> layers{};
    AFIELD() std::vector<Assisi::ECS::TerrainChange> changes{};
    /// The grey that marks it in the area map.
    AFIELD() uint8_t grey = 0u;
    AFIELD() Assisi::ECS::TerrainEdge edge = TerrainEdge::Soft;

    friend bool operator==(const TerrainArea &, const TerrainArea &) = default;
};

/// @brief What lies where two areas meet, instead of what their own edges say.
ASTRUCT()
struct TerrainBorder
{
    /// What covers the strip between them, as in an area.
    AFIELD() Assisi::Core::AssetId flatMaterial{};
    AFIELD() Assisi::Core::AssetId steepMaterial{};
    AFIELD() std::vector<Assisi::ECS::TerrainLayer> layers{};
    AFIELD() std::vector<Assisi::ECS::TerrainChange> changes{};
    /// Metres across the strip, half of it in each area; zero for none.
    AFIELD(min = 0) float stripWidth = 0.f;
    /// The greys that mark the two areas.
    AFIELD() uint8_t firstGrey = 0u;
    AFIELD() uint8_t secondGrey = 0u;
    AFIELD() Assisi::ECS::TerrainEdge edge = TerrainEdge::Soft;

    friend bool operator==(const TerrainBorder &, const TerrainBorder &) = default;
};

/// @brief A material painted by hand: wholly where the mask is white, partly
/// where it is grey, over whatever else is there.
ASTRUCT()
struct TerrainPaint
{
    /// A file of the ground mask kind.
    AFIELD() Assisi::Core::AssetId mask{};
    AFIELD() Assisi::Core::AssetId material{};

    friend bool operator==(const TerrainPaint &, const TerrainPaint &) = default;
};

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
    /// What covers the ground, or its flatter parts when there is a steep
    /// material, wherever no area says otherwise.
    AFIELD() Assisi::Core::AssetId material{};
    /// What covers steep ground. None makes slopes as flat ground is.
    AFIELD() Assisi::Core::AssetId steepMaterial{};
    /// A file of the ground mask kind whose greys say which area each spot is
    /// in. None makes all of it one area.
    AFIELD() Assisi::Core::AssetId areaMap{};
    /// Those of the area map covered in a way of their own.
    AFIELD() std::vector<Assisi::ECS::TerrainArea> areas{};
    /// Where two areas meet in a way of their own.
    AFIELD() std::vector<Assisi::ECS::TerrainBorder> borders{};
    /// Each over the ones before it, and all of them over everything else.
    AFIELD() std::vector<Assisi::ECS::TerrainPaint> paint{};
    /// Over the two materials above, each over the ones before it.
    AFIELD() std::vector<Assisi::ECS::TerrainLayer> layers{};
    AFIELD() std::vector<Assisi::ECS::TerrainChange> changes{};
    /// Metres along each side.
    AFIELD(min = 0.01) float width = kDefaultTerrainWidth;
    /// Where black in the image is, in metres above the entity.
    AFIELD() float lowest = 0.f;
    /// Where white in the image is, in metres above the entity.
    AFIELD() float highest = kDefaultTerrainHighest;
    /// Metres the material's textures cover before they repeat.
    AFIELD(min = 0.01) float textureSize = kDefaultTerrainTextureSize;
    /// Metres between the points that remember which materials are where. The
    /// nearest that halves the ground evenly is used.
    AFIELD(min = 0.01) float materialSpacing = kDefaultTerrainMaterialSpacing;
    /// How ground in none of `areas` turns into an area beside it.
    AFIELD() Assisi::ECS::TerrainEdge edge = TerrainEdge::Soft;

    friend bool operator==(const Terrain &, const Terrain &) = default;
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
