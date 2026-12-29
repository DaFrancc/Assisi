/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Editor/TerrainFields.hpp>

#include <Assisi/Core/Reflect/ContainerOps.hpp>
#include <Assisi/Core/Reflect/StructMeta.hpp>

#include <algorithm>
#include <cstddef>
#include <string_view>

ASSISI_REFLECTED_STRUCT(Assisi::ECS::TerrainChange);

namespace Assisi::Editor
{
namespace
{

using Core::Reflect::FieldMeta;
using Core::Reflect::FieldType;

constexpr std::string_view kEdgeType = "Assisi::ECS::TerrainEdge";

} // namespace

std::optional<TerrainNumbers> TerrainNumbersIn(void *object, std::span<const FieldMeta> fields, const FieldMeta &field)
{
    if (field.type != FieldType::Vector || field.container->elementType != FieldType::Struct ||
        field.structSpec != Core::Reflect::StructTraits<ECS::TerrainChange>::Spec())
    {
        return std::nullopt;
    }
    const std::span<const FieldMeta>::iterator edge =
        std::ranges::find_if(fields, [](const FieldMeta &beside)
                             { return beside.type == FieldType::Enum && beside.enumType == kEdgeType; });
    if (edge == fields.end())
    {
        return std::nullopt;
    }
    std::byte *bytes = static_cast<std::byte *>(object);
    return TerrainNumbers{
        .changes = static_cast<std::vector<ECS::TerrainChange> *>(static_cast<void *>(bytes + field.offset)),
        .edge = *static_cast<const ECS::TerrainEdge *>(static_cast<const void *>(bytes + edge->offset))};
}

bool IsTerrainValueChanged(std::span<const ECS::TerrainChange> changes, ECS::TerrainValue what)
{
    return std::ranges::contains(changes, what, &ECS::TerrainChange::what);
}

void ChangeTerrainValue(std::vector<ECS::TerrainChange> &changes, ECS::TerrainValue what, float value)
{
    ResetTerrainValue(changes, what);
    changes.push_back(ECS::TerrainChange{.value = value, .what = what});
}

void ResetTerrainValue(std::vector<ECS::TerrainChange> &changes, ECS::TerrainValue what)
{
    std::erase_if(changes, [what](const ECS::TerrainChange &change) { return change.what == what; });
}

} // namespace Assisi::Editor
