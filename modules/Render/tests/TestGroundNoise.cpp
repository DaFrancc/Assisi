/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestGroundNoise.cpp
/// @brief The noise ground is shaded with has no seam where it repeats, stays
/// in range and uses it, and its two fields are unrelated.

#include <doctest/doctest.h>

#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/GroundNoise.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

using namespace Assisi;
using namespace Assisi::Render;

namespace
{

/// The most a field can change from one texel to the next: all of its range
/// across a cell, at the steepest an eased step gets, which is one and a half
/// times even.
constexpr float kMostStep = 2.0f * 1.5f / static_cast<float>(kGroundNoiseTexelsPerCell);

glm::vec2 At(const std::vector<glm::vec2> &noise, uint32_t x, uint32_t z)
{
    return noise[static_cast<size_t>(z % kGroundNoiseSize) * kGroundNoiseSize + x % kGroundNoiseSize];
}

float Larger(glm::vec2 value)
{
    return std::max(std::abs(value.x), std::abs(value.y));
}

} // namespace

TEST_CASE("The ground's noise is smooth everywhere, across the edges it repeats at too")
{
    const std::vector<glm::vec2> noise = MakeGroundNoise();
    REQUIRE(noise.size() == static_cast<size_t>(kGroundNoiseSize) * kGroundNoiseSize);
    float steepest = 0.0f;
    for (uint32_t z = 0; z < kGroundNoiseSize; ++z)
    {
        for (uint32_t x = 0; x < kGroundNoiseSize; ++x)
        {
            steepest = std::max({steepest, Larger(At(noise, x + 1u, z) - At(noise, x, z)),
                                 Larger(At(noise, x, z + 1u) - At(noise, x, z))});
        }
    }
    CHECK(steepest <= kMostStep);
}

TEST_CASE("The ground's noise has two unrelated fields, each around zero and using most of its range")
{
    const std::vector<glm::vec2> noise = MakeGroundNoise();
    glm::vec2 lowest(1.0f);
    glm::vec2 highest(-1.0f);
    glm::dvec2 sum(0.0);
    glm::dvec2 squares(0.0);
    double together = 0.0;
    for (const glm::vec2 value : noise)
    {
        lowest = glm::min(lowest, value);
        highest = glm::max(highest, value);
        sum += glm::dvec2(value);
        squares += glm::dvec2(value * value);
        together += static_cast<double>(value.x) * static_cast<double>(value.y);
    }
    const double count = static_cast<double>(noise.size());
    for (int32_t field = 0; field < 2; ++field)
    {
        CHECK(lowest[field] >= -1.0f);
        CHECK(highest[field] <= 1.0f);
        CHECK(lowest[field] < -0.9f);
        CHECK(highest[field] > 0.9f);
        CHECK(std::abs(sum[field] / count) < 0.1);
    }
    CHECK(std::abs(together) / std::sqrt(squares.x * squares.y) < 0.1);
}
