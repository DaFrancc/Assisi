/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestPlacementList.cpp
/// @brief A placement list is read from comma-separated text, sorted into
/// squares without losing which row was which, and loads back as it was cooked.

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Geometry/PlacementList.hpp>
#include <Assisi/Geometry/PlacementListImport.hpp>
#include <Assisi/Math/Float.hpp>

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace Assisi;
using Geometry::Placement;
using Geometry::PlacementList;
using Geometry::PlacementSquare;

namespace
{

std::span<const std::byte> BytesOf(std::string_view text)
{
    return std::as_bytes(std::span<const char>(text));
}

PlacementList Imported(std::string_view text)
{
    std::string problem;
    std::expected<PlacementList, Core::AssetError> list = Geometry::ImportPlacementList(BytesOf(text), problem);
    REQUIRE_MESSAGE(list.has_value(), problem);
    return *list;
}

/// Why @p text is refused.
std::string ProblemWith(std::string_view text)
{
    std::string problem;
    CHECK_FALSE(Geometry::ImportPlacementList(BytesOf(text), problem).has_value());
    return problem;
}

const Placement &Numbered(const PlacementList &list, std::uint32_t number)
{
    return list.placements[list.places[number]];
}

void CheckNear(glm::vec3 left, glm::vec3 right)
{
    CHECK(Math::NearlyEqual(left.x, right.x, 1e-5f));
    CHECK(Math::NearlyEqual(left.y, right.y, 1e-5f));
    CHECK(Math::NearlyEqual(left.z, right.z, 1e-5f));
}

/// Rows in four squares, two kinds taking turns.
constexpr std::string_view kGrove = "kind,x,y,z,yaw_rad,scale\n"
                                    "pine,70,1,5,0,1\n"
                                    "rock,3,2,5,0,2\n"
                                    "pine,-1,3,5,0,3\n"
                                    "rock,71,4,6,0,4\n"
                                    "pine,4,5,6,0,5\n"
                                    "pine,4,6,-6,0,6\n";

} // namespace

TEST_CASE("PlacementList: columns are found by name, in any order")
{
    const PlacementList list = Imported("note,scale,z,kind,y,x,yaw_rad\r\n"
                                        "tall, 2.5 ,3,pine,2,1,0\r\n"
                                        "\r\n"
                                        ",1,30,rock,20,10,0");
    REQUIRE(list.placements.size() == 2);
    CHECK(list.kinds == std::vector<std::string>{"pine", "rock"});
    CheckNear(Numbered(list, 0).position, glm::vec3(1.f, 2.f, 3.f));
    CHECK(Math::NearlyEqual(Numbered(list, 0).size, 2.5f, 1e-5f));
    CheckNear(Numbered(list, 1).position, glm::vec3(10.f, 20.f, 30.f));
    CHECK(list.kinds[Numbered(list, 1).kind] == "rock");
}

TEST_CASE("PlacementList: a copy is rolled, then pitched, then turned")
{
    constexpr float kQuarter = std::numbers::pi_v<float> / 2.f;
    const std::string quarter = std::to_string(kQuarter);
    const PlacementList turned = Imported("kind,x,y,z,yaw_rad,scale\nlog,0,0,0," + quarter + ",1\n");
    CheckNear(turned.placements[0].rotation * glm::vec3(1.f, 0.f, 0.f), glm::vec3(0.f, 0.f, -1.f));

    const PlacementList leaning = Imported("kind,x,y,z,yaw_rad,scale,pitch_rad,roll_rad\nlog,0,0,0," + quarter + ",1," +
                                           quarter + "," + quarter + "\n");
    // Up rolls to -x, which pitching leaves alone, and turning takes to +z.
    CheckNear(leaning.placements[0].rotation * glm::vec3(0.f, 1.f, 0.f), glm::vec3(0.f, 0.f, 1.f));
}

TEST_CASE("PlacementList: squares hold every placement once, and rows keep their numbers")
{
    const PlacementList list = Imported(kGrove);
    REQUIRE(list.squares.size() == 4);
    std::uint32_t next = 0u;
    for (const PlacementSquare &square : list.squares)
    {
        CHECK(square.firstPlacement == next);
        CHECK(square.placementCount > 0u);
        std::uint32_t lastKind = 0u;
        for (std::uint32_t place = next; place < next + square.placementCount; ++place)
        {
            const Placement &placement = list.placements[place];
            CHECK(placement.position.x >= square.corner.x);
            CHECK(placement.position.x < square.corner.x + Geometry::kPlacementSquareSize);
            CHECK(placement.position.z >= square.corner.y);
            CHECK(placement.position.z < square.corner.y + Geometry::kPlacementSquareSize);
            CHECK(placement.kind >= lastKind);
            lastKind = placement.kind;
        }
        next += square.placementCount;
    }
    CHECK(next == list.placements.size());
    for (std::uint32_t number = 0; number < list.places.size(); ++number)
    {
        CHECK(Numbered(list, number).number == number);
        // The rows' heights and sizes count up from 1.
        CHECK(Math::NearlyEqual(Numbered(list, number).position.y, static_cast<float>(number + 1u), 1e-5f));
    }
}

TEST_CASE("PlacementList: a file that cannot be read says which line and why")
{
    CHECK(ProblemWith("kind,x,y,yaw_rad,scale\n").contains("'z'"));
    CHECK(ProblemWith("").contains("'kind'"));
    constexpr std::string_view kHeader = "kind,x,y,z,yaw_rad,scale\n";
    const std::string first = std::string{kHeader} + "pine,1,2,3,0,1\n";
    const std::string wrong = ProblemWith(first + "\npine,1,2,three,0,1\n");
    CHECK(wrong.contains("Line 4"));
    CHECK(wrong.contains("'z'"));
    CHECK(ProblemWith(first + "pine,1,2\n").contains("Line 3"));
    CHECK(ProblemWith(first + ",1,2,3,0,1\n").contains("names no kind"));
    CHECK(ProblemWith(first + "pine,1,2,3,0,0\n").contains("'scale'"));
    CHECK_FALSE(ProblemWith(first + "pine,nan,2,3,0,1\n").empty());
    CHECK_FALSE(ProblemWith(first + "pine,1e9,2,3,0,1\n").empty());
}

TEST_CASE("PlacementList: cooks and loads back the same, through the asset kind")
{
    const Core::AssetKind *kind = Core::AssetKindRegistry::Instance().Find(Geometry::kPlacementListKind);
    const Core::AssetCookStep *step = Core::AssetKindRegistry::Instance().CookStepFor(Geometry::kPlacementListKind);
    REQUIRE(kind != nullptr);
    REQUIRE(step != nullptr);
    CHECK(Core::AssetKindRegistry::Instance().KindForNewFile(".aplc") == kind);
    CHECK_FALSE(Core::AssetKindRegistry::Instance().Reads(Geometry::kPlacementListKind, ".csv"));

    const std::expected<std::vector<std::byte>, Core::AssetError> payload =
        step->cook(BytesOf(kGrove), Core::NoCookContext());
    REQUIRE(payload.has_value());
    const std::expected<std::shared_ptr<void>, Core::AssetError> loaded = kind->load(*payload);
    REQUIRE(loaded.has_value());
    const PlacementList &list = *static_cast<const PlacementList *>(loaded->get());
    const PlacementList direct = Imported(kGrove);
    CHECK(list.kinds == direct.kinds);
    CHECK(list.places == direct.places);
    REQUIRE(list.placements.size() == direct.placements.size());
    for (std::size_t place = 0; place < list.placements.size(); ++place)
    {
        CheckNear(list.placements[place].position, direct.placements[place].position);
        CHECK(list.placements[place].kind == direct.placements[place].kind);
        CHECK(Math::NearlyEqual(list.placements[place].size, direct.placements[place].size, 1e-5f));
    }
    CHECK_FALSE(step->cook(BytesOf("kind,x\n"), Core::NoCookContext()).has_value());
}

TEST_CASE("PlacementList: a damaged payload is refused")
{
    const std::vector<std::byte> payload = Geometry::WritePlacementList(Imported(kGrove));
    for (std::size_t size = 0; size < payload.size(); ++size)
    {
        CHECK_FALSE(Geometry::ReadPlacementList(std::span(payload).first(size)).has_value());
    }
    std::vector<std::byte> longer = payload;
    longer.push_back(std::byte{0});
    CHECK_FALSE(Geometry::ReadPlacementList(longer).has_value());
}

TEST_CASE("PlacementList: placements that cannot be drawn are refused")
{
    const std::vector<std::string> kinds{"pine"};
    CHECK(Geometry::MakePlacementList(kinds, {Placement{}}).has_value());
    CHECK_FALSE(Geometry::MakePlacementList(kinds, {Placement{.kind = 1u}}).has_value());
    CHECK_FALSE(Geometry::MakePlacementList(kinds, {Placement{.size = -1.f}}).has_value());
    CHECK_FALSE(
        Geometry::MakePlacementList(kinds, {Placement{.size = std::numeric_limits<float>::infinity()}}).has_value());
    CHECK_FALSE(Geometry::MakePlacementList(kinds, {Placement{.rotation = glm::quat(0.f, 0.f, 0.f, 0.f)}}).has_value());
}
