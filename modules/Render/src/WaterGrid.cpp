/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/WaterGrid.hpp>

#include <Assisi/Geometry/Bounds.hpp>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>

namespace Assisi::Render
{
namespace
{

/// What decides whether a node is drawn, beyond how far it is.
struct Cover
{
    /// The covered rectangle, in the region's frame.
    glm::dvec2 min{0.0};
    glm::dvec2 max{0.0};
    const WaterRegion *region = nullptr;
    const WaterGridView *view = nullptr;
};

bool Overlaps(const Cover &cover, const PatchSquare &node)
{
    return node.corner.x < cover.max.x && node.corner.y < cover.max.y && node.corner.x + node.side > cover.min.x &&
           node.corner.y + node.side > cover.min.y;
}

/// Whether any of a node, raised and lowered by the waves, is in the frustum.
bool InFrustum(const Cover &cover, const PatchWalk &walk, const PatchSquare &node)
{
    if (cover.view->frustum == nullptr)
    {
        return true;
    }
    const glm::vec2 axisX = cover.region->axisX;
    const glm::vec2 axisZ(-axisX.y, axisX.x);
    const glm::vec2 low(node.corner - walk.camera);
    const glm::vec2 high(node.corner + glm::dvec2(node.side) - walk.camera);
    glm::vec2 boxMin(std::numeric_limits<float>::max());
    glm::vec2 boxMax(-std::numeric_limits<float>::max());
    for (const glm::vec2 local : {low, glm::vec2(high.x, low.y), glm::vec2(low.x, high.y), high})
    {
        const glm::vec2 world = local.x * axisX + local.y * axisZ;
        boxMin = glm::min(boxMin, world);
        boxMax = glm::max(boxMax, world);
    }
    const float surface = static_cast<float>(-walk.height);
    const float reach = cover.view->waveReach;
    return cover.view->frustum->IntersectsAabb(
        Geometry::Aabb{.min = glm::vec3(boxMin.x - reach, surface - reach, boxMin.y - reach),
                       .max = glm::vec3(boxMax.x + reach, surface + reach, boxMax.y + reach)});
}

} // namespace

float WaterNodeSize(uint32_t level)
{
    return static_cast<float>(kPatchQuads) * kWaterFinestSpacing * std::exp2(static_cast<float>(level));
}

float WaterLodRange(uint32_t level)
{
    return kPatchRangeScale * WaterNodeSize(level);
}

float WaterMorph(float distance, uint32_t level)
{
    return PatchMorph(distance, WaterLodRange(level));
}

glm::dvec2 RegionPosition(const WaterRegion &region, glm::dvec3 world)
{
    const glm::dvec2 offset(world.x - region.origin.x, world.z - region.origin.z);
    const glm::dvec2 axisX(region.axisX);
    const glm::dvec2 axisZ(-axisX.y, axisX.x);
    return glm::dvec2(glm::dot(offset, axisX), glm::dot(offset, axisZ));
}

void SelectWaterNodes(const WaterRegion &region, const WaterGridView &view, std::vector<WaterNode> &nodes)
{
    nodes.clear();
    const double reach = static_cast<double>(view.drawDistance);
    const PatchWalk walk{.camera = RegionPosition(region, view.camera),
                         .height = view.camera.y - region.origin.y,
                         .drawDistance = reach};
    if (reach <= 0.0 || std::abs(walk.height) >= reach)
    {
        return;
    }
    Cover cover{.min = walk.camera - glm::dvec2(reach),
                .max = walk.camera + glm::dvec2(reach),
                .region = &region,
                .view = &view};
    const bool endless = region.halfExtent.x <= 0.0f || region.halfExtent.y <= 0.0f;
    if (!endless)
    {
        cover.min = glm::max(cover.min, -glm::dvec2(region.halfExtent));
        cover.max = glm::min(cover.max, glm::dvec2(region.halfExtent));
        if (cover.min.x >= cover.max.x || cover.min.y >= cover.max.y)
        {
            return;
        }
    }

    // The coarsest level is the first whose nodes span half the covered width,
    // so a handful of roots tile it.
    const glm::dvec2 covered = cover.max - cover.min;
    const double needed = 0.5 * std::max(covered.x, covered.y);
    uint32_t top = 0u;
    while (top + 1u < kMaxWaterLevels && static_cast<double>(WaterNodeSize(top)) < needed)
    {
        ++top;
    }
    const double rootSize = static_cast<double>(WaterNodeSize(top));
    const glm::dvec2 first = glm::floor(cover.min / rootSize);
    const glm::dvec2 last = glm::ceil(cover.max / rootSize);
    for (double z = first.y; z < last.y; z += 1.0)
    {
        for (double x = first.x; x < last.x; x += 1.0)
        {
            WalkPatches(
                walk, PatchSquare{.corner = glm::dvec2(x, z) * rootSize, .side = rootSize, .level = top},
                [&](const PatchSquare &node) { return Overlaps(cover, node) && InFrustum(cover, walk, node); },
                [&](const PatchSquare &node)
                {
                    nodes.push_back(WaterNode{.corner = glm::vec2(node.corner - walk.camera),
                                              .size = static_cast<float>(node.side),
                                              .level = node.level});
                });
        }
    }
}

} // namespace Assisi::Render
