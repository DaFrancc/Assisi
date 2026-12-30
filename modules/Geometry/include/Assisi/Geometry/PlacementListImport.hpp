/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file PlacementListImport.hpp
/// @brief A placement list from the text file its author or another tool wrote,
///        for the cook and the editor. A shipped game reads cooked ones only.

#include <Assisi/Core/Errors.hpp>
#include <Assisi/Geometry/PlacementList.hpp>

#include <cstddef>
#include <expected>
#include <span>
#include <string>

namespace Assisi::Geometry
{

/// @brief The placements in the comma-separated text @p file, one to a line.
///
/// The first line names the columns: `kind`, `x`, `y`, `z`, `yaw_rad` and
/// `scale`, in any order, and `pitch_rad` and `roll_rad` when something leans.
/// A copy is rolled about its z axis first, then pitched about x, then turned
/// about y. Columns of other names are ignored, so a tool may keep notes of its
/// own in the file.
///
/// @param problem Set on failure to a sentence naming the line and what is
///                wrong with it.
/// @return the list; CorruptAsset when a column is missing or a line cannot be
///         read.
[[nodiscard]] std::expected<PlacementList, Core::AssetError> ImportPlacementList(std::span<const std::byte> file,
                                                                                 std::string &problem);

} // namespace Assisi::Geometry
