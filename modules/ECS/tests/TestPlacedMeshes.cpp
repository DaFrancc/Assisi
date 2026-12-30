/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <doctest/doctest.h>

#include <Assisi/ECS/PlacedMeshes.hpp>

#include <cstdint>
#include <vector>

namespace ECS = Assisi::ECS;

TEST_CASE("A hidden copy is listed once")
{
    ECS::PlacedMeshes placed;
    CHECK(ECS::HidePlaced(placed, 7u));
    CHECK(ECS::HidePlaced(placed, 2u));
    CHECK(ECS::HidePlaced(placed, 40u));
    CHECK_FALSE(ECS::HidePlaced(placed, 7u));
    CHECK(placed.hidden == std::vector<uint32_t>{7u, 2u, 40u});
}

TEST_CASE("Showing a copy puts back that one only")
{
    ECS::PlacedMeshes placed;
    placed.hidden = {2u, 7u, 40u};
    CHECK(ECS::ShowPlaced(placed, 7u));
    CHECK_FALSE(ECS::ShowPlaced(placed, 7u));
    CHECK_FALSE(ECS::ShowPlaced(placed, 41u));
    CHECK_FALSE(ECS::IsPlacedHidden(placed, 7u));
    CHECK(ECS::IsPlacedHidden(placed, 2u));
    CHECK(ECS::IsPlacedHidden(placed, 40u));
}
