/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestShadowScroll.cpp
/// @brief A map slid over holds what the same map drawn whole would.
///
/// That is the whole claim, so it is checked as one: a small map is kept in
/// plain memory, casters are drawn into it as the pass draws them, and after
/// every step the slid map is compared with one drawn from nothing.

#include <doctest/doctest.h>

#include <Assisi/Render/ShadowScroll.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

using namespace Assisi::Render;
using Assisi::Geometry::BoundingSphere;

namespace
{
constexpr std::uint32_t kResolution = 64;
constexpr float kNothing = 1.f;

/// Between a depth reached by many moves and one reached at once: far less than
/// the thickness of anything, and more than the roundings add up to.
constexpr float kSameDepth = 2e-4f;

/// The nearest cascade of a camera at @p eye.
ShadowCascade MapAt(const glm::vec3 &eye, const glm::vec3 &lightDirection)
{
    CascadeFitParams params;
    params.cameraView = glm::translate(glm::mat4(1.f), -eye);
    params.tanHalfFovY = 0.5f;
    params.lightDirection = lightDirection;
    params.settings.cascadeCount = 1;
    params.settings.maxDistance = 20.f;
    params.settings.resolution = 1024;
    ShadowCascade map = FitCascades(params).cascades[0];
    // The least a map may have is more than these need: the same box, snapped
    // already, in larger texels.
    map.worldUnitsPerTexel = 2.f * map.extent / static_cast<float>(kResolution);
    return map;
}

using Map = std::vector<float>;

ShadowView ViewOf(const ShadowCascade &map)
{
    ShadowView view;
    view.viewProjection = map.viewProjection;
    view.rect = ShadowViewRect{.x = 0, .y = 0, .width = kResolution, .height = kResolution};
    view.targetResolution = kResolution;
    view.orthographic = true;
    return view;
}

/// Draws each caster as a disc facing the light, the way the pass would: taken
/// by the view's own cull, held to its scissor, flattened onto the near side.
void Draw(Map &into, const ShadowCascade &map, const ShadowViewPart &part, const std::vector<BoundingSphere> &casters)
{
    ShadowView view = ViewOf(map);
    view.part = part;
    const Frustum frustum = ShadowViewCullFrustum(view);
    const nvrhi::Rect scissor = ShadowViewViewportState(view).scissorRects[0];
    for (const BoundingSphere &caster : casters)
    {
        if (!frustum.IntersectsSphere(caster))
        {
            continue;
        }
        const glm::vec4 clip = map.viewProjection * glm::vec4(caster.center, 1.f);
        const glm::vec2 middle = (glm::vec2(clip.x, -clip.y) * 0.5f + 0.5f) * static_cast<float>(kResolution);
        const float reach = caster.radius / map.worldUnitsPerTexel;
        const float depth = std::clamp(clip.z, 0.f, kNothing);
        for (int row = scissor.minY; row < scissor.maxY; ++row)
        {
            for (int column = scissor.minX; column < scissor.maxX; ++column)
            {
                const glm::vec2 centre(static_cast<float>(column) + 0.5f, static_cast<float>(row) + 0.5f);
                float &texel = into[static_cast<std::size_t>(row) * kResolution + static_cast<std::size_t>(column)];
                if (glm::distance(centre, middle) <= reach)
                {
                    texel = std::min(texel, depth);
                }
            }
        }
    }
}

Map DrawnWhole(const ShadowCascade &map, const std::vector<BoundingSphere> &casters)
{
    Map out(static_cast<std::size_t>(kResolution) * kResolution, kNothing);
    Draw(out, map, ShadowViewPart{}, casters);
    return out;
}

/// shadow_depth_restore.frag over a whole map.
Map Moved(const Map &from, const ShadowScroll &scroll)
{
    Map out(from.size(), kNothing);
    constexpr int kSide = static_cast<int>(kResolution);
    for (int row = 0; row < kSide; ++row)
    {
        for (int column = 0; column < kSide; ++column)
        {
            const glm::ivec2 source = glm::ivec2(column, row) + scroll.texels;
            if (source.x < 0 || source.y < 0 || source.x >= kSide || source.y >= kSide)
            {
                continue;
            }
            const float stored = from[static_cast<std::size_t>(source.y * kSide + source.x)];
            const bool unknown = stored <= 0.f && scroll.depth < 0.f;
            out[static_cast<std::size_t>(row * kSide + column)] =
                stored >= kNothing || unknown ? kNothing : std::clamp(stored - scroll.depth, 0.f, kNothing);
        }
    }
    return out;
}

/// Texels of @p slid that are not what @p whole has. A disc's rim falls either
/// side of a texel's centre by rounding, so a texel that agrees with neither
/// answer around it is what counts.
std::uint32_t WrongTexels(const Map &slid, const Map &whole)
{
    std::uint32_t wrong = 0;
    for (std::size_t i = 0; i < slid.size(); ++i)
    {
        wrong += std::abs(slid[i] - whole[i]) > kSameDepth ? 1u : 0u;
    }
    return wrong;
}

/// Casters all around the origin, many of them far toward the sun: more than the
/// map is deep, so some are flattened onto its near side.
std::vector<BoundingSphere> Scattered(const glm::vec3 &lightDirection)
{
    std::mt19937 random(7u);
    std::uniform_real_distribution<float> across(-60.f, 60.f);
    std::uniform_real_distribution<float> along(-40.f, 500.f);
    std::uniform_real_distribution<float> size(0.7f, 4.f);
    const glm::mat3 toWorld(glm::transpose(LightRotation(lightDirection)));
    std::vector<BoundingSphere> casters;
    constexpr std::uint32_t kCasters = 1500;
    for (std::uint32_t i = 0; i < kCasters; ++i)
    {
        casters.push_back(
            BoundingSphere{toWorld * glm::vec3(across(random), across(random), along(random)), size(random)});
    }
    return casters;
}

const glm::vec3 kSlantingLight = glm::normalize(glm::vec3(0.5f, -0.8f, 0.3f));
} // namespace

TEST_CASE("A map slid over again and again holds what one drawn whole does")
{
    const std::vector<BoundingSphere> casters = Scattered(kSlantingLight);
    ShadowCascade map = MapAt(glm::vec3(0.f), kSlantingLight);
    Map slid = DrawnWhole(map, casters);
    const float step = map.extent - map.radius;

    // Toward the sun, away from it, and every other way round it.
    std::mt19937 random(11u);
    std::uniform_real_distribution<float> away(-1.f, 1.f);
    glm::vec3 eye(0.f);
    constexpr std::uint32_t kSteps = 200;
    std::uint32_t towardSun = 0;
    std::uint32_t flattened = 0;
    std::uint32_t wrong = 0;
    for (std::uint32_t i = 0; i < kSteps; ++i)
    {
        eye += glm::vec3(away(random), away(random), away(random)) * step * 1.5f - eye * 0.05f;
        const std::optional<ScrolledCascade> next = ScrollCascade(map, MapAt(eye, kSlantingLight));
        REQUIRE(next);
        slid = Moved(slid, next->scroll);
        const ShadowScrollParts parts = UncoveredBy(next->scroll, kResolution, 0.f);
        for (std::uint32_t part = 0; part < parts.count; ++part)
        {
            Draw(slid, next->cascade, parts.parts[part], casters);
        }
        map = next->cascade;
        towardSun += next->scroll.depth < 0.f ? 1u : 0u;

        const Map whole = DrawnWhole(map, casters);
        flattened += static_cast<std::uint32_t>(std::ranges::count(whole, 0.f));
        wrong += WrongTexels(slid, whole);
    }
    // The run went both ways along the light, past casters the map cannot hold.
    CHECK(towardSun > kSteps / 4u);
    CHECK(towardSun < 3u * kSteps / 4u);
    CHECK(flattened > 0u);
    CHECK(wrong < kSteps / 4u); // a rim here and there, of 4096 texels a step
}

TEST_CASE("A slid map lies on the texels it was drawn on, wherever it is wanted")
{
    const ShadowCascade kept = MapAt(glm::vec3(0.f), kSlantingLight);
    // Wanted under a sun that has turned a little, whose own lattice is another.
    const glm::vec3 turned = glm::normalize(kSlantingLight + glm::vec3(0.0005f, 0.f, 0.f));
    const ShadowCascade wanted = MapAt(glm::vec3(1.3f, 0.2f, -0.9f), turned);
    const std::optional<ScrolledCascade> next = ScrollCascade(kept, wanted);
    REQUIRE(next);

    // A place moves by exactly what the scroll says.
    const glm::vec3 place(2.f, 1.f, 3.f);
    const glm::vec3 before(kept.viewProjection * glm::vec4(place, 1.f));
    const glm::vec3 after(next->cascade.viewProjection * glm::vec4(place, 1.f));
    const float half = 0.5f * static_cast<float>(kResolution);
    CHECK((before.x - after.x) * half == doctest::Approx(static_cast<float>(next->scroll.texels.x)).epsilon(1e-3));
    CHECK((after.y - before.y) * half == doctest::Approx(static_cast<float>(next->scroll.texels.y)).epsilon(1e-3));
    CHECK(before.z - after.z == doctest::Approx(next->scroll.depth).epsilon(1e-3));

    // Its centre is the wanted one's to within a texel, and is its box's middle.
    CHECK(glm::distance(next->cascade.center, wanted.center) < kept.worldUnitsPerTexel);
    const glm::vec3 centre(next->cascade.viewProjection * glm::vec4(next->cascade.center, 1.f));
    CHECK(std::abs(centre.x) < 1e-4f);
    CHECK(std::abs(centre.y) < 1e-4f);

    // Along the light it moves in steps a 16-bit map can hold.
    const float steps = next->scroll.depth * 65535.f;
    CHECK(std::abs(steps - std::round(steps)) < 1e-2f);
}

TEST_CASE("A map of another size, or mostly left behind, is not slid over")
{
    const ShadowCascade kept = MapAt(glm::vec3(0.f), kSlantingLight);
    CHECK(ScrollCascade(kept, kept));

    ShadowCascade larger = kept;
    larger.extent *= 1.01f;
    CHECK_FALSE(ScrollCascade(kept, larger));
    CHECK_FALSE(ScrollCascade(ShadowCascade{}, ShadowCascade{}));

    const glm::vec3 across(glm::transpose(LightRotation(kSlantingLight))[0]);
    ShadowCascade wanted = kept;
    wanted.center = kept.center + across * kept.extent * 0.9f;
    CHECK(ScrollCascade(kept, wanted));
    wanted.center = kept.center + across * kept.extent * 1.1f;
    CHECK_FALSE(ScrollCascade(kept, wanted));
    wanted.center = kept.center + kSlantingLight * kept.depthRange * 0.6f;
    CHECK_FALSE(ScrollCascade(kept, wanted));
}

TEST_CASE("What a scroll uncovers is every texel that holds nothing, once")
{
    for (const glm::ivec2 texels : {glm::ivec2(5, 3), glm::ivec2(-5, 3), glm::ivec2(5, -3), glm::ivec2(-5, -3),
                                    glm::ivec2(0, 7), glm::ivec2(-7, 0), glm::ivec2(0, 0)})
    {
        CAPTURE(texels.x);
        CAPTURE(texels.y);
        const ShadowScrollParts parts = UncoveredBy(ShadowScroll{.texels = texels, .depth = 0.01f}, kResolution, 0.f);
        std::vector<std::uint32_t> covered(static_cast<std::size_t>(kResolution) * kResolution, 0u);
        for (std::uint32_t part = 0; part < parts.count; ++part)
        {
            const ShadowViewRect &rect = parts.parts[part].rect;
            for (std::uint32_t row = rect.y; row < rect.y + rect.height; ++row)
            {
                for (std::uint32_t column = rect.x; column < rect.x + rect.width; ++column)
                {
                    ++covered[row * kResolution + column];
                }
            }
        }
        CHECK(std::ranges::all_of(covered, [](std::uint32_t times) { return times == 1u; }));
        // The slab is the last, over what was kept, and takes only what is deep.
        CHECK(parts.parts[parts.count - 1u].from == doctest::Approx(0.99f));
    }
    // Nothing moved, nothing to draw.
    CHECK(UncoveredBy(ShadowScroll{}, kResolution, 0.f).count == 0u);
}

TEST_CASE("The slab of depth is widened by what a caster's bias can move it")
{
    constexpr float kMargin = 0.002f;
    const ShadowScrollParts away = UncoveredBy(ShadowScroll{.depth = 0.01f}, kResolution, kMargin);
    REQUIRE(away.count == 1u);
    CHECK(away.parts[0].from == doctest::Approx(0.988f));
    CHECK(away.parts[0].to == 1.f);

    // Toward the sun it stays open: anything up there may be what was flattened.
    const ShadowScrollParts toward = UncoveredBy(ShadowScroll{.depth = -0.01f}, kResolution, kMargin);
    REQUIRE(toward.count == 1u);
    CHECK(toward.parts[0].from == 0.f);
    CHECK(toward.parts[0].to == doctest::Approx(0.012f));
}

TEST_CASE("A view's part takes the casters that touch it and no others")
{
    const ShadowCascade map = MapAt(glm::vec3(0.f), kSlantingLight);
    ShadowView view = ViewOf(map);
    const glm::mat4 toWorld = glm::inverse(map.viewProjection);
    // A small caster at a texel and a depth of the map.
    const auto at = [&toWorld](float column, float row, float depth)
    {
        const glm::vec2 clip = glm::vec2(column, -row) * (2.f / static_cast<float>(kResolution)) + glm::vec2(-1.f, 1.f);
        return BoundingSphere{glm::vec3(toWorld * glm::vec4(clip, depth, 1.f)), 0.01f};
    };

    view.part = ShadowViewPart{.rect = {.x = 60, .y = 0, .width = 4, .height = 10}};
    CHECK(ShadowViewCullFrustum(view).IntersectsSphere(at(62.f, 5.f, 0.5f)));
    CHECK(ShadowViewCullFrustum(view).IntersectsSphere(at(62.f, 5.f, -3.f))); // toward the sun it is open
    CHECK_FALSE(ShadowViewCullFrustum(view).IntersectsSphere(at(58.f, 5.f, 0.5f)));
    CHECK_FALSE(ShadowViewCullFrustum(view).IntersectsSphere(at(62.f, 12.f, 0.5f)));
    // Nor does a caster that touches it draw past it.
    const nvrhi::Rect scissor = ShadowViewViewportState(view).scissorRects[0];
    CHECK(scissor.minX == 60);
    CHECK(scissor.maxX == 64);
    CHECK(scissor.minY == 0);
    CHECK(scissor.maxY == 10);

    view.part = ShadowViewPart{};
    view.part.from = 0.9f;
    CHECK(ShadowViewCullFrustum(view).IntersectsSphere(at(5.f, 60.f, 0.95f)));
    CHECK_FALSE(ShadowViewCullFrustum(view).IntersectsSphere(at(5.f, 60.f, 0.8f)));
    CHECK_FALSE(ShadowViewCullFrustum(view).IntersectsSphere(at(5.f, 60.f, -3.f)));
    // A part of no width leaves the scissor on the whole view.
    CHECK(ShadowViewViewportState(view).scissorRects[0].maxX == static_cast<int>(kResolution));
}
