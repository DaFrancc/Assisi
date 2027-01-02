/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <doctest/doctest.h>

#include <Assisi/Render/Sway.hpp>

#include "GustsTesting.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

using namespace Assisi::Render;
using Assisi::Geometry::VertexWind;

namespace
{

constexpr float kTreeHeight = 20.0f;
constexpr float kRadius = 100.0f;
constexpr glm::dvec3 kCamera(250.5, 12.0, -480.25);

/// A wind toward the east, steady unless @p gustFactor says otherwise.
Gusts Wind(float speed, float gustFactor = 1.0f)
{
    return Gusts{.toward = {1.0f, 0.0f}, .speed = speed, .gustFactor = gustFactor};
}

SwayView ViewAt(const Gusts &gusts, double seconds, glm::dvec3 camera = kCamera)
{
    return MakeSwayView(After(gusts, seconds), SwaySettings{.radius = kRadius}, camera, seconds);
}

/// Where the top of a tree standing at @p foot is carried at @p seconds.
glm::vec3 TopOffset(const Gusts &gusts, glm::vec3 foot, double seconds)
{
    const SwayView view = ViewAt(gusts, seconds);
    return SwayOffset(view.constants, SwingAt(view, foot, kTreeHeight, 1.0f), VertexWind{}, foot,
                      glm::vec3(0.0f, kTreeHeight, 0.0f));
}

/// Where a branch's tip is carried past its trunk at @p seconds. It reaches
/// @p out from the trunk, along x and z, halfway up the tree.
glm::vec3 BranchOffset(glm::vec2 out, double seconds)
{
    const glm::vec3 foot(5.0f, 0.0f, 5.0f);
    const glm::vec3 tip(out.x, 0.5f * kTreeHeight, out.y);
    const SwayView view = ViewAt(Wind(10.0f), seconds);
    const Swing swing = SwingAt(view, foot, kTreeHeight, 1.0f);
    return SwayOffset(view.constants, swing, VertexWind{.Bend = 255, .Branch = 90}, foot, tip) -
           SwayOffset(view.constants, swing, VertexWind{}, foot, tip);
}

/// How far that tip gets from the middle of its swing.
float BranchSwing(glm::vec2 out)
{
    glm::vec3 least(1e9f);
    glm::vec3 most(-1e9f);
    for (double seconds = 0.0; seconds < 30.0; seconds += 0.05)
    {
        least = glm::min(least, BranchOffset(out, seconds));
        most = glm::max(most, BranchOffset(out, seconds));
    }
    return 0.5f * glm::length(most - least);
}

} // namespace

TEST_CASE("Still air, no radius, no amount and a model of no height each leave a model still")
{
    const glm::vec3 foot(5.0f, 0.0f, 5.0f);
    CHECK(SwingAt(ViewAt(Wind(0.0f), 3.0), foot, kTreeHeight, 1.0f).lean == 0.0f);
    CHECK(SwingAt(ViewAt(Wind(10.0f), 3.0), foot, kTreeHeight, 0.0f).lean == 0.0f);
    CHECK(SwingAt(ViewAt(Wind(10.0f), 3.0), foot, 0.0f, 1.0f).lean == 0.0f);
    const SwayView off = MakeSwayView(Wind(10.0f), SwaySettings{.radius = 0.0f}, kCamera, 3.0);
    CHECK(SwingAt(off, foot, kTreeHeight, 1.0f).lean == 0.0f);
    CHECK(SwingAt(off, glm::vec3(0.0f), kTreeHeight, 1.0f).lean == 0.0f);
    CHECK(PackSwing(Swing{}) == 0u);
}

TEST_CASE("A tree leans with the wind, harder in a stronger one and never past its limit")
{
    const glm::vec3 foot(5.0f, 0.0f, 5.0f);
    const float breeze = SwingAt(ViewAt(Wind(5.0f), 3.0), foot, kTreeHeight, 1.0f).lean;
    const float gale = SwingAt(ViewAt(Wind(20.0f), 3.0), foot, kTreeHeight, 1.0f).lean;
    CHECK(breeze == doctest::Approx(0.5f));
    CHECK(gale == doctest::Approx(4.0f * breeze));
    CHECK(SwingAt(ViewAt(Wind(5.0f), 3.0), foot, kTreeHeight, 2.0f).lean == doctest::Approx(2.0f * breeze));
    CHECK(SwingAt(ViewAt(Wind(400.0f), 3.0), foot, kTreeHeight, 1.0f).lean <= 0.14f * kTreeHeight + 1e-4f);
    // The top is always carried downwind, whatever moment of its swing it is at.
    for (double seconds = 0.0; seconds < 10.0; seconds += 0.25)
    {
        CHECK(TopOffset(Wind(5.0f), foot, seconds).x > 0.0f);
    }
}

TEST_CASE("A gust bends the trees it passes over more than the rest")
{
    const SwayView view = ViewAt(Wind(8.0f, 1.8f), 40.0);
    for (float x = -60.0f; x <= 60.0f; x += 15.0f)
    {
        const glm::vec3 foot(x, 0.0f, 10.0f);
        const float lean = SwingAt(view, foot, kTreeHeight, 1.0f).lean;
        const float gust =
            GustSpeed(After(Wind(8.0f, 1.8f), 40.0), glm::dvec2(kCamera.x + static_cast<double>(x), kCamera.z + 10.0));
        CHECK(lean == doctest::Approx(0.005f * gust * kTreeHeight).epsilon(1e-3));
    }
}

TEST_CASE("A tree's foot stays where it is and it bends more the higher up")
{
    const glm::vec3 foot(5.0f, 0.0f, 5.0f);
    const SwayView view = ViewAt(Wind(10.0f), 3.0);
    const Swing swing = SwingAt(view, foot, kTreeHeight, 1.0f);
    CHECK(SwayOffset(view.constants, swing, VertexWind{}, foot, glm::vec3(0.0f)) == glm::vec3(0.0f));
    CHECK(SwayOffset(view.constants, swing, VertexWind{}, foot, glm::vec3(0.0f, -2.0f, 0.0f)) == glm::vec3(0.0f));
    float last = 0.0f;
    for (float above = 2.0f; above <= kTreeHeight; above += 2.0f)
    {
        const float moved =
            glm::length(SwayOffset(view.constants, swing, VertexWind{}, foot, glm::vec3(0.0f, above, 0.0f)));
        CHECK(moved > last);
        last = moved;
    }
}

TEST_CASE("Models move less toward the radius and stand still past it")
{
    const SwayView view = ViewAt(Wind(10.0f), 3.0);
    const float near = SwingAt(view, glm::vec3(10.0f, 0.0f, 0.0f), kTreeHeight, 1.0f).lean;
    CHECK(SwingAt(view, glm::vec3(69.0f, 0.0f, 0.0f), kTreeHeight, 1.0f).lean == doctest::Approx(near));
    float last = near;
    for (float distance = 72.0f; distance < kRadius; distance += 3.0f)
    {
        const float lean = SwingAt(view, glm::vec3(distance, 0.0f, 0.0f), kTreeHeight, 1.0f).lean;
        CHECK(lean < last);
        last = lean;
    }
    CHECK(last < 0.05f * near);
    CHECK(SwingAt(view, glm::vec3(kRadius, 0.0f, 0.0f), kTreeHeight, 1.0f).lean == 0.0f);
    CHECK(SwingAt(view, glm::vec3(0.0f, 0.0f, 3.0f * kRadius), kTreeHeight, 1.0f).lean == 0.0f);
}

TEST_CASE("Two trees a few metres apart are not in step")
{
    const Gusts gusts = Wind(10.0f);
    for (const glm::vec3 apart :
         {glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(2.0f, 0.0f, 2.0f)})
    {
        float widest = 0.0f;
        for (double seconds = 0.0; seconds < 10.0; seconds += 0.25)
        {
            const glm::vec3 foot(5.0f, 0.0f, 5.0f);
            widest = std::max(widest,
                              glm::length(TopOffset(gusts, foot, seconds) - TopOffset(gusts, foot + apart, seconds)));
        }
        CHECK(widest > 0.1f);
    }
}

TEST_CASE("A tree moves the same wherever the camera is, hours into play and far from the origin")
{
    const Gusts gusts = Wind(10.0f, 1.5f);
    const VertexWind leaf{.Bend = 200, .Branch = 90, .Leaf = 30, .Flutter = 255};
    for (const double seconds : {2.0, 7200.5, 1.0e6})
    {
        CAPTURE(seconds);
        const glm::dvec3 tree(250010.0, 3.0, -480004.0);
        glm::vec3 first(0.0f);
        bool seen = false;
        for (const glm::dvec3 beside : {glm::dvec3(4.0, 1.0, 2.0), glm::dvec3(-20.0, 5.0, 11.0), glm::dvec3(0.0)})
        {
            const SwayView view = ViewAt(gusts, seconds, tree + beside);
            const glm::vec3 foot(-beside);
            const glm::vec3 moved = SwayOffset(view.constants, SwingAt(view, foot, kTreeHeight, 1.0f), leaf, foot,
                                               glm::vec3(2.0f, 15.0f, 1.0f));
            first = seen ? first : moved;
            seen = true;
            CHECK(glm::length(moved - first) < 2e-3f);
        }
        CHECK(glm::length(first) > 0.1f);
    }
}

TEST_CASE("A branch moves as its bend says and a leaf as its flutter does, each in its own time")
{
    const glm::vec3 foot(5.0f, 0.0f, 5.0f);
    const SwayView view = ViewAt(Wind(10.0f), 3.0);
    const Swing swing = SwingAt(view, foot, kTreeHeight, 1.0f);
    const auto moved = [&](VertexWind wind)
    { return SwayOffset(view.constants, swing, wind, foot, glm::vec3(1.0f, 8.0f, 3.0f)); };
    const glm::vec3 trunk = moved(VertexWind{});

    // Where a branch leaves its trunk its bend is 0, and it must move with the
    // trunk whichever branch it is, or it would come off.
    CHECK(moved(VertexWind{.Branch = 120}) == trunk);
    CHECK(moved(VertexWind{.Branch = 120, .Leaf = 77}) == trunk);
    CHECK(moved(VertexWind{.Bend = 255, .Branch = 10}) != moved(VertexWind{.Bend = 255, .Branch = 120}));
    CHECK(moved(VertexWind{.Leaf = 10, .Flutter = 255}) != moved(VertexWind{.Leaf = 120, .Flutter = 255}));
    CHECK(glm::length(moved(VertexWind{.Bend = 255, .Branch = 10}) - trunk) >
          glm::length(moved(VertexWind{.Bend = 60, .Branch = 10}) - trunk));
}

TEST_CASE("A branch's tip goes to and fro along a line and never round in a circle")
{
    for (const glm::vec2 out : {glm::vec2(0.0f, 4.0f), glm::vec2(3.0f, 2.0f), glm::vec2(-4.0f, 1.0f)})
    {
        const glm::vec3 first = BranchOffset(out, 0.0);
        glm::vec3 line(0.0f);
        for (double seconds = 0.05; seconds < 10.0; seconds += 0.05)
        {
            const glm::vec3 moved = BranchOffset(out, seconds) - first;
            line = glm::length(moved) > glm::length(line) ? moved : line;
        }
        REQUIRE(glm::length(line) > 0.05f);
        line = glm::normalize(line);
        for (double seconds = 0.0; seconds < 10.0; seconds += 0.05)
        {
            const glm::vec3 moved = BranchOffset(out, seconds) - first;
            CHECK(glm::length(moved - glm::dot(moved, line) * line) < 1e-4f);
        }
    }
}

TEST_CASE("The wind carries a branch across it downwind, and lets one in the lee swing most")
{
    // The wind blows along x.
    constexpr float kLength = 4.0f;
    for (const float across : {kLength, -kLength})
    {
        for (double seconds = 0.0; seconds < 10.0; seconds += 0.25)
        {
            CHECK(BranchOffset(glm::vec2(0.0f, across), seconds).x > 0.0f);
        }
    }
    CHECK(BranchSwing(glm::vec2(kLength, 0.0f)) > 1.5f * BranchSwing(glm::vec2(-kLength, 0.0f)));
}

TEST_CASE("A swing builds up and dies down")
{
    // The farthest the top gets in each stretch of one swing.
    constexpr double kStretch = 4.0;
    const glm::vec3 foot(5.0f, 0.0f, 5.0f);
    float weakest = 1e9f;
    float strongest = 0.0f;
    for (double start = 0.0; start < 60.0; start += kStretch)
    {
        float least = 1e9f;
        float most = -1e9f;
        for (double seconds = start; seconds < start + kStretch; seconds += 0.05)
        {
            const float x = TopOffset(Wind(10.0f), foot, seconds).x;
            least = std::min(least, x);
            most = std::max(most, x);
        }
        weakest = std::min(weakest, most - least);
        strongest = std::max(strongest, most - least);
    }
    CHECK(strongest > 1.3f * weakest);
}

TEST_CASE("Leaves flutter no farther in a gale than in a breeze")
{
    const glm::vec3 foot(5.0f, 0.0f, 5.0f);
    const auto flutter = [&](float speed)
    {
        const SwayView view = ViewAt(Wind(speed), 3.0);
        return SwingAt(view, foot, kTreeHeight, 1.0f).lean * view.constants.leafAndPlace.w;
    };
    CHECK(flutter(2.0f) < flutter(4.0f));
    CHECK(flutter(20.0f) == doctest::Approx(flutter(5.0f)));
}

TEST_CASE("Nothing moves farther than the reach its bounds are grown by, and it is as tight as the shader's")
{
    const glm::vec3 foot(5.0f, 0.0f, 5.0f);
    const Gusts gusts = Wind(30.0f, 1.5f);
    float farthest = 0.0f;
    float reach = 0.0f;
    for (double seconds = 0.0; seconds < 20.0; seconds += 0.1)
    {
        const SwayView view = ViewAt(gusts, seconds);
        const Swing swing = SwingAt(view, foot, kTreeHeight, 1.0f);
        for (const uint8_t part : {uint8_t{0}, uint8_t{80}, uint8_t{160}, uint8_t{240}})
        {
            const VertexWind tip{.Bend = 255, .Branch = part, .Leaf = part, .Flutter = 255};
            const float moved =
                glm::length(SwayOffset(view.constants, swing, tip, foot, glm::vec3(1.0f, kTreeHeight, 4.0f)));
            CHECK(moved <= SwayReach(swing));
            farthest = std::max(farthest, moved);
        }
        reach = std::max(reach, SwayReach(swing));
        CHECK(SwayReach(swing) <= MaxSwayReach(kTreeHeight, 1.0f) * 1.0001f);
    }
    CHECK(farthest > 0.5f * reach);
    // wind/sway_reach.glsl's kSwayFarthest.
    CHECK(SwayReach(Swing{.lean = 1.0f}) == doctest::Approx(2.405f));
}

TEST_CASE("A swing survives its packing")
{
    const Swing swing{.lean = 0.83f, .perHeight = 1.0f / kTreeHeight};
    const Swing read = UnpackSwing(PackSwing(swing));
    CHECK(read.lean == doctest::Approx(swing.lean).epsilon(1e-3));
    CHECK(read.perHeight == doctest::Approx(swing.perHeight).epsilon(1e-3));
}

TEST_CASE("The sway radius is brought into range")
{
    CHECK(Sanitized(SwaySettings{.radius = -5.0f}).radius == 0.0f);
    CHECK(Sanitized(SwaySettings{.radius = 1.0e9f}).radius == kMaxSwayRadius);
    CHECK(Sanitized(SwaySettings{.radius = std::numeric_limits<float>::quiet_NaN()}) == SwaySettings{});
    CHECK(Sanitized(SwaySettings{.radius = 40.0f}).radius == 40.0f);
}
