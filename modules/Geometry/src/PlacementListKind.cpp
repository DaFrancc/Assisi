/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file PlacementListKind.cpp
/// @brief Registers the placement list kind: the format one comes in, and
///        loading a cooked one.

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Geometry/PlacementList.hpp>

#include <string>

namespace Assisi::Geometry
{

namespace
{

// Text in the form of a .csv, under an extension of its own: a .csv is a table
// of words or anything else, and must not become a list of placements by being
// put in the asset folder.
[[maybe_unused]] const bool kRegistered = Core::AssetKindRegistry::Instance().Register(
    Core::MakeAssetKind<PlacementList>(std::string{kPlacementListKindName},
                                       {Core::AssetFormat{.extension = ".aplc", .preferred = true}},
                                       ReadPlacementList));

} // namespace

} // namespace Assisi::Geometry
