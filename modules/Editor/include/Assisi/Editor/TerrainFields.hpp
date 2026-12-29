/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file TerrainFields.hpp
/// @brief The numbers of a Terrain that follow its picks until set by hand, as
///        the Inspector shows them: every one with its value, rather than the
///        list of those changed.

#include <Assisi/Core/Reflect/FieldMeta.hpp>
#include <Assisi/ECS/Terrain.hpp>

#include <optional>
#include <span>
#include <vector>

namespace Assisi::Editor
{

/// @brief A list of changes, and the pick its other numbers follow.
struct TerrainNumbers
{
    std::vector<ECS::TerrainChange> *changes = nullptr;
    ECS::TerrainEdge edge = ECS::TerrainEdge::Soft;
};

/// @brief The numbers @p field of @p object holds changes to, or nothing when
///        it is any other field. @p fields describes @p object, which holds the
///        pick beside the list: a Terrain, an area or a border.
[[nodiscard]] std::optional<TerrainNumbers> TerrainNumbersIn(void *object,
                                                             std::span<const Core::Reflect::FieldMeta> fields,
                                                             const Core::Reflect::FieldMeta &field);

/// @brief Whether @p what is set by hand in @p changes.
[[nodiscard]] bool IsTerrainValueChanged(std::span<const ECS::TerrainChange> changes, ECS::TerrainValue what);

/// @brief Sets @p what by hand, in place of any earlier change to it.
void ChangeTerrainValue(std::vector<ECS::TerrainChange> &changes, ECS::TerrainValue what, float value);

/// @brief Makes @p what follow the picks again.
void ResetTerrainValue(std::vector<ECS::TerrainChange> &changes, ECS::TerrainValue what);

} // namespace Assisi::Editor
