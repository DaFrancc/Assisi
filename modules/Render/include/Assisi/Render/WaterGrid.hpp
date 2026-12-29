/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file WaterGrid.hpp
/// @brief The patches a water surface is drawn with: PatchGrid's, over a flat
/// plane.
///
/// Nodes sit on a grid fixed to the water body, so a vertex never slides across
/// the waves as the camera moves; only a whole patch changes level.

#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Frustum.hpp>
#include <Assisi/Render/PatchGrid.hpp>

#include <cstdint>
#include <vector>

namespace Assisi::Render
{

/// @brief Metres between the vertices of the finest level.
inline constexpr float kWaterFinestSpacing = 0.25f;

/// @brief The most levels a walk descends.
inline constexpr uint32_t kMaxWaterLevels = 16u;

/// @brief Where a body of water lies: its centre and height, which way its own
/// x axis points, and how far it reaches.
struct WaterRegion
{
    /// The centre, in the world; y is the water's height.
    glm::dvec3 origin{0.0};
    /// The body's x axis across the world, along world x and z: a unit vector.
    /// Its z axis is this turned a quarter to the right, seen from above.
    glm::vec2 axisX{1.0f, 0.0f};
    /// Half its width along its own x and z, in metres. Zero is endless.
    glm::vec2 halfExtent{0.0f};
};

/// @brief What one frame's walk is measured from.
struct WaterGridView
{
    glm::dvec3 camera{0.0};
    /// The frustum, measured from the camera; null draws every node in range.
    const Frustum *frustum = nullptr;
    /// Nothing further than this is drawn, in metres.
    float drawDistance = 0.0f;
    /// How far the waves can move the surface from its plane in any direction,
    /// in metres, so a node is not culled while its waves still show.
    float waveReach = 0.0f;
};

/// @brief One patch to draw.
struct WaterNode
{
    /// The corner nearest the body's negative x and z, in the body's frame,
    /// measured from the camera.
    glm::vec2 corner{0.0f};
    /// Its side, in metres.
    float size = 0.0f;
    uint32_t level = 0u;
};

/// @brief The side of a node at @p level, in metres.
[[nodiscard]] float WaterNodeSize(uint32_t level);

/// @brief How far from the camera @p level is drawn, in metres.
[[nodiscard]] float WaterLodRange(uint32_t level);

/// @brief How far a vertex @p distance metres from the camera, in a patch at
/// @p level, has blended toward the next level: 0 not at all, 1 wholly.
[[nodiscard]] float WaterMorph(float distance, uint32_t level);

/// @brief @p world measured in @p region's own frame from its centre, along
/// its x and z axes.
[[nodiscard]] glm::dvec2 RegionPosition(const WaterRegion &region, glm::dvec3 world);

/// @brief Replaces @p nodes with the patches that draw @p region from @p view.
void SelectWaterNodes(const WaterRegion &region, const WaterGridView &view, std::vector<WaterNode> &nodes);

} // namespace Assisi::Render
