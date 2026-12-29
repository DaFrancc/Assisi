/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file HeightmapKind.cpp
/// @brief Registers the heightmap kind: the format one comes in, and loading a
///        cooked one.

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Geometry/Heightmap.hpp>

#include <string>

namespace Assisi::Geometry
{

namespace
{

// Not preferred: a new .png is a texture far more often than a heightmap, so
// it stays one until its author says otherwise.
[[maybe_unused]] const bool kRegistered = Core::AssetKindRegistry::Instance().Register(Core::MakeAssetKind<Heightmap>(
    std::string{kHeightmapKindName}, {Core::AssetFormat{.extension = ".png"}}, ReadHeightmap));

} // namespace

} // namespace Assisi::Geometry
