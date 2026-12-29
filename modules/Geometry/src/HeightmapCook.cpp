/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file HeightmapCook.cpp
/// @brief The heightmap kind's cook step: the image's heights at a size whose
///        quads halve evenly, stored as they are kept in memory.

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Geometry/Heightmap.hpp>
#include <Assisi/Geometry/HeightmapImport.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>

namespace Assisi::Geometry
{

namespace
{

/// Raise when the step would cook the same file differently.
constexpr uint32_t kHeightmapCookVersion = 1;

std::expected<std::vector<std::byte>, Core::AssetError> CookHeightmap(std::span<const std::byte> source)
{
    const std::expected<Heightmap, Core::AssetError> heightmap = ImportHeightmap(source);
    if (!heightmap)
    {
        return std::unexpected(heightmap.error());
    }
    return WriteHeightmap(*heightmap);
}

[[maybe_unused]] const bool kRegistered = Core::AssetKindRegistry::Instance().RegisterCookStep(
    Core::MakeAssetCookStep(kHeightmapKind, kHeightmapCookVersion, CookHeightmap));

} // namespace

} // namespace Assisi::Geometry
