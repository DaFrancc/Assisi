/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestTerrainFields.cpp
/// @brief The Inspector's view of a Terrain's numbers: found on a terrain, an
///        area and a border and nowhere else, changed one at a time, and
///        following the picks again once reset.

#include <doctest/doctest.h>

#include <Assisi/Core/Reflect/ComponentRegistry.hpp>
#include <Assisi/Core/Reflect/StructMeta.hpp>
#include <Assisi/ECS/Terrain.hpp>
#include <Assisi/Editor/TerrainFields.hpp>
#include <Assisi/Runtime/TerrainRules.hpp>

#include <optional>
#include <span>
#include <string_view>

ASSISI_REFLECTED_STRUCT(Assisi::ECS::TerrainArea);
ASSISI_REFLECTED_STRUCT(Assisi::ECS::TerrainBorder);

using namespace Assisi;
using Core::Reflect::FieldMeta;
using Core::Reflect::StructTraits;
using ECS::TerrainEdge;
using ECS::TerrainValue;
using Editor::TerrainNumbers;

namespace
{

std::span<const FieldMeta> TerrainFields()
{
    const Core::Reflect::ComponentMeta *meta = Core::Reflect::ComponentRegistry::Instance().Find("Terrain");
    REQUIRE(meta != nullptr);
    return meta->fields;
}

/// The numbers of the field called @p name, or of none.
std::optional<TerrainNumbers> NumbersOf(void *object, std::span<const FieldMeta> fields, std::string_view name)
{
    for (const FieldMeta &field : fields)
    {
        if (field.name == name)
        {
            return Editor::TerrainNumbersIn(object, fields, field);
        }
    }
    FAIL("no such field");
    return std::nullopt;
}

} // namespace

TEST_CASE("The numbers of a terrain, an area and a border come with the edge picked beside them")
{
    ECS::Terrain terrain;
    terrain.edge = TerrainEdge::Wide;
    std::optional<TerrainNumbers> numbers = NumbersOf(&terrain, TerrainFields(), "changes");
    REQUIRE(numbers.has_value());
    CHECK(numbers->changes == &terrain.changes);
    CHECK(numbers->edge == TerrainEdge::Wide);

    ECS::TerrainArea area;
    area.edge = TerrainEdge::Hard;
    numbers = NumbersOf(&area, StructTraits<ECS::TerrainArea>::Spec()->fields, "changes");
    REQUIRE(numbers.has_value());
    CHECK(numbers->changes == &area.changes);
    CHECK(numbers->edge == TerrainEdge::Hard);

    ECS::TerrainBorder border;
    border.edge = TerrainEdge::Wide;
    numbers = NumbersOf(&border, StructTraits<ECS::TerrainBorder>::Spec()->fields, "changes");
    REQUIRE(numbers.has_value());
    CHECK(numbers->changes == &border.changes);
    CHECK(numbers->edge == TerrainEdge::Wide);
}

TEST_CASE("Any other field is not a list of changes")
{
    ECS::Terrain terrain;
    CHECK_FALSE(NumbersOf(&terrain, TerrainFields(), "layers").has_value());
    CHECK_FALSE(NumbersOf(&terrain, TerrainFields(), "areas").has_value());
    CHECK_FALSE(NumbersOf(&terrain, TerrainFields(), "width").has_value());
}

TEST_CASE("A number changed by hand stays while the picks move the others, until it is reset")
{
    ECS::Terrain terrain;
    Editor::ChangeTerrainValue(terrain.changes, TerrainValue::EdgeWidth, 3.f);
    Editor::ChangeTerrainValue(terrain.changes, TerrainValue::SteepFrom, 50.f);
    Editor::ChangeTerrainValue(terrain.changes, TerrainValue::EdgeWidth, 4.f);
    // Once each, however often it is changed.
    CHECK(terrain.changes.size() == 2u);
    CHECK(Editor::IsTerrainValueChanged(terrain.changes, TerrainValue::EdgeWidth));
    CHECK_FALSE(Editor::IsTerrainValueChanged(terrain.changes, TerrainValue::EdgeWander));

    terrain.edge = TerrainEdge::Wide;
    CHECK(Runtime::TerrainValueOf(TerrainValue::EdgeWidth, terrain.edge, terrain.changes) == 4.f);
    CHECK(Runtime::TerrainValueOf(TerrainValue::EdgeWander, terrain.edge, terrain.changes) ==
          Runtime::PickedTerrainValue(TerrainValue::EdgeWander, TerrainEdge::Wide));

    Editor::ResetTerrainValue(terrain.changes, TerrainValue::EdgeWidth);
    CHECK_FALSE(Editor::IsTerrainValueChanged(terrain.changes, TerrainValue::EdgeWidth));
    CHECK(Runtime::TerrainValueOf(TerrainValue::EdgeWidth, terrain.edge, terrain.changes) ==
          Runtime::PickedTerrainValue(TerrainValue::EdgeWidth, TerrainEdge::Wide));
    CHECK(Runtime::TerrainValueOf(TerrainValue::SteepFrom, terrain.edge, terrain.changes) == 50.f);
}
