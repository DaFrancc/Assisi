/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file PlacementListCook.cpp
/// @brief The placement list kind's cook step: the file's rows, checked and packed.

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Geometry/PlacementList.hpp>
#include <Assisi/Geometry/PlacementListImport.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace Assisi::Geometry
{

namespace
{

/// Raise when the step would cook the same file differently.
constexpr uint32_t kPlacementListCookVersion = 1;

std::expected<std::vector<std::byte>, Core::AssetError> CookPlacementList(std::span<const std::byte> source,
                                                                  const Core::AssetCookContext &context)
{
    std::string problem;
    const std::expected<PlacementList, Core::AssetError> list = ImportPlacementList(source, problem);
    if (!list)
    {
        context.Report(problem);
        return std::unexpected(list.error());
    }
    return WritePlacementList(*list);
}

[[maybe_unused]] const bool kRegistered = Core::AssetKindRegistry::Instance().RegisterCookStep(
    Core::MakeContextCookStep(kPlacementListKind, kPlacementListCookVersion, CookPlacementList, {}));

} // namespace

} // namespace Assisi::Geometry
