/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <doctest/doctest.h>

#include <Assisi/App/LaunchBloom.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

using namespace Assisi;

namespace
{

constexpr App::BloomColors kColors{.petal = {0.1f, 0.2f, 0.3f, 1.f}, .edge = {0.9f, 0.8f, 0.4f, 1.f}};

/// How many pixels apart the points looked at are.
constexpr uint32_t kStep = 20;

std::vector<Mondrian::QuadInstance> BloomAt(Mondrian::Extent window, double progress)
{
    Mondrian::DrawList list;
    App::DrawPetals(list, window, kColors, progress);
    const std::span<const Mondrian::QuadInstance> quads = list.Instances();
    return {quads.begin(), quads.end()};
}

bool IsPetal(const Mondrian::QuadInstance &quad)
{
    return quad.color.r == kColors.petal.r && quad.color.a == 1.f && quad.rect.width > 0.f;
}

bool Holds(const Mondrian::QuadInstance &circle, float x, float y)
{
    const float radius = circle.rect.width / 2.f;
    return std::hypot(x - (circle.rect.x + radius), y - (circle.rect.y + radius)) <= radius;
}

/// How many of the points looked at, corners included, no petal covers.
std::size_t Uncovered(Mondrian::Extent window, double progress)
{
    const std::vector<Mondrian::QuadInstance> quads = BloomAt(window, progress);
    std::size_t uncovered = 0;
    for (uint32_t y = 0; y <= window.height; y += kStep)
    {
        for (uint32_t x = 0; x <= window.width; x += kStep)
        {
            bool covered = false;
            for (const Mondrian::QuadInstance &quad : quads)
            {
                covered = covered || (IsPetal(quad) && Holds(quad, static_cast<float>(x), static_cast<float>(y)));
            }
            uncovered += covered ? 0U : 1U;
        }
    }
    return uncovered;
}

/// How strongly the petals' own edges show.
float LineOpacity(double progress)
{
    Mondrian::DrawList list;
    App::DrawPetalLines(list, {.width = 1920, .height = 1080}, kColors, progress);
    REQUIRE(!list.Instances().empty());
    return list.Instances().front().borderColor.a;
}

std::size_t OpenPetals(double progress)
{
    std::size_t open = 0;
    for (const Mondrian::QuadInstance &quad : BloomAt({.width = 1920, .height = 1080}, progress))
    {
        open += IsPetal(quad) ? 1U : 0U;
    }
    return open;
}

} // namespace

TEST_CASE("LaunchBloom: the finished flower covers a window of any shape")
{
    CHECK(Uncovered({.width = 1920, .height = 1080}, 1.0) == 0);
    CHECK(Uncovered({.width = 3440, .height = 1440}, 1.0) == 0);
    CHECK(Uncovered({.width = 1080, .height = 1920}, 1.0) == 0);
    CHECK(Uncovered({.width = 1000, .height = 1000}, 1.0) == 0);
    CHECK(Uncovered({.width = 1920, .height = 1080}, App::kBloomEnd) == 0);
    CHECK(Uncovered({.width = 1920, .height = 1080}, 0.6) > 0);
}

TEST_CASE("LaunchBloom: the petals open one after another")
{
    CHECK(OpenPetals(0.0) == 0);
    std::size_t before = 0;
    constexpr int32_t kSamples = 200;
    for (int32_t i = 0; i <= kSamples; ++i)
    {
        const std::size_t open = OpenPetals(static_cast<double>(i) / kSamples);
        CHECK(open >= before);
        CHECK(open <= before + 1);
        before = open;
    }
    CHECK(before == 12);
}

TEST_CASE("LaunchBloom: the lines go on over the covered window, then fade away")
{
    CHECK(LineOpacity(1.1) > 0.4f);
    CHECK(LineOpacity(1.5) > 0.f);
    CHECK(LineOpacity(1.5) < LineOpacity(1.1));
    CHECK(LineOpacity(App::kBloomEnd) == doctest::Approx(0.f));
}

TEST_CASE("LaunchBloom: the launch screen starts as it was and is gone at the end")
{
    CHECK(App::BloomCardScale(0.0) == doctest::Approx(1.f));
    CHECK(App::BloomCardScale(0.06) < 1.f);
    CHECK(App::BloomCardScale(1.0) == doctest::Approx(1.f));
    CHECK(App::BloomCardOpacity(0.0) == doctest::Approx(1.f));
    CHECK(App::BloomCardOpacity(1.0) == doctest::Approx(0.f));
}
