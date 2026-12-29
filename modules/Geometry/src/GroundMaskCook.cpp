/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file GroundMaskCook.cpp
/// @brief The ground mask kind's cook step: the image's greys, stored as they
///        are kept in memory.

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Geometry/GroundMask.hpp>
#include <Assisi/Geometry/GroundMaskImport.hpp>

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
constexpr uint32_t kGroundMaskCookVersion = 1;

std::expected<std::vector<std::byte>, Core::AssetError> CookGroundMask(std::span<const std::byte> source)
{
    const std::expected<GroundMask, Core::AssetError> mask = ImportGroundMask(source);
    if (!mask)
    {
        return std::unexpected(mask.error());
    }
    return WriteGroundMask(*mask);
}

[[maybe_unused]] const bool kRegistered = Core::AssetKindRegistry::Instance().RegisterCookStep(
    Core::MakeAssetCookStep(kGroundMaskKind, kGroundMaskCookVersion, CookGroundMask));

} // namespace

} // namespace Assisi::Geometry
