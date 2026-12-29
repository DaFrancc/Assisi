/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file GroundRules.hpp
/// @brief Which material covers ground where: one list of rules, and the map of
///        materials they give.
///
/// The list is all that decides the ground. Whatever an author sets, such as a
/// material for steep ground or a painted path, becomes rules in it.

#include <Assisi/Geometry/GroundMask.hpp>
#include <Assisi/Geometry/Heightmap.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

namespace Assisi::Core
{
class JobSystem;
}

namespace Assisi::Geometry
{

/// @brief The most materials one ground may have: a point names its two in a
/// byte each.
inline constexpr uint32_t kMaxGroundMaterials = 256u;

/// @brief How many different areas a mask can tell apart: one a grey.
inline constexpr uint32_t kMaxGroundAreas = 256u;

/// @brief The fewest and the most points along a ground map's side.
inline constexpr uint32_t kMinGroundMapSize = 33u;
inline constexpr uint32_t kMaxGroundMapSize = 4097u;

/// @brief A GroundRule's region when it is for all of them.
inline constexpr uint16_t kEveryRegion = 0xFFFFu;
/// @brief A GroundRule's mask when nothing painted limits it.
inline constexpr uint16_t kNoGroundMask = 0xFFFFu;
/// @brief A GroundBorder's strip when it has none.
inline constexpr uint16_t kNoGroundStrip = 0xFFFFu;

/// @brief The values a rule applies between. At each end it fades out over
/// `fade`, half of it outside the range, or stops at once when that is zero.
struct GroundRange
{
    float low = std::numeric_limits<float>::lowest();
    float high = std::numeric_limits<float>::max();
    float fade = 0.0f;

    bool operator==(const GroundRange &) const = default;
};

/// @brief Puts one material on the ground wherever its region, its slope, its
/// height and its mask all say.
struct GroundRule
{
    /// Degrees from level.
    GroundRange slope{};
    /// Metres, measured as GroundInputs::lowest is.
    GroundRange height{};
    /// The region it is for, or kEveryRegion.
    uint16_t region = kEveryRegion;
    /// Which of GroundInputs::masks says how much of it there is, or
    /// kNoGroundMask.
    uint16_t mask = kNoGroundMask;
    uint8_t material = 0u;

    bool operator==(const GroundRule &) const = default;
};

/// @brief How one region turns into another.
struct GroundEdge
{
    /// Metres the two mix over, or zero to change at once.
    float width = 0.0f;
    /// Metres the line between them wanders to either side of where it was
    /// drawn.
    float wander = 0.0f;

    bool operator==(const GroundEdge &) const = default;
};

/// @brief What lies between two regions.
struct GroundBorder
{
    /// Between the two, or between each of them and the strip.
    GroundEdge edge{};
    /// Metres the strip reaches into each of the two.
    float stripReach = 0.0f;
    /// The region whose rules cover the strip, or kNoGroundStrip.
    uint16_t strip = kNoGroundStrip;

    bool operator==(const GroundBorder &) const = default;
};

/// @brief Everything that decides which material is where.
///
/// A region is a part of the ground with rules of its own: an area of the area
/// mask, or a strip along a border. Those the mask can name come first, and
/// region 0 is everywhere there is no mask.
struct GroundRules
{
    /// Each covers the ones before it. Those for every region cover all others,
    /// whatever their place.
    std::vector<GroundRule> rules;
    /// The border between areas a and b, at a * areaRegions + b and again at
    /// b * areaRegions + a.
    std::vector<GroundBorder> borders;
    /// The region each grey of the area mask names.
    std::array<uint16_t, kMaxGroundAreas> regionOfGrey{};
    /// How many regions the area mask can name.
    uint16_t areaRegions = 1u;

    bool operator==(const GroundRules &) const = default;
};

/// @brief The rules and all they read.
struct GroundInputs
{
    GroundRules rules;
    std::shared_ptr<const Heightmap> heightmap;
    /// Which area each spot is in; null when all of it is region 0.
    std::shared_ptr<const GroundMask> areas;
    /// What GroundRule::mask names. The rules of a null one do nothing.
    std::vector<std::shared_ptr<const GroundMask>> masks;
    /// Metres along each side.
    float width = 1.0f;
    /// The height a stored 0 stands for, in metres.
    float lowest = 0.0f;
    /// Metres from that to the height a stored 65535 stands for.
    float heightRange = 0.0f;
    /// Points along each side of the map.
    uint32_t size = kMinGroundMapSize;

    bool operator==(const GroundInputs &) const = default;
};

/// @brief The two materials there is most of at a point.
struct GroundPoint
{
    uint8_t first = 0u;
    uint8_t second = 0u;
    /// How much of the two is the second, of 255. Never more than half.
    uint8_t secondShare = 0u;
    uint8_t unused = 0u;

    bool operator==(const GroundPoint &) const = default;
};
static_assert(sizeof(GroundPoint) == 4u, "A ground map is uploaded as it is, four bytes a point.");

/// @brief The materials of a square of ground, a point at each corner and
/// evenly between.
struct GroundMap
{
    /// Rows from north to south, each from west to east.
    std::vector<GroundPoint> points;
    /// Points along each side: a power of two, and one more.
    uint32_t size = 0u;

    [[nodiscard]] GroundPoint At(uint32_t x, uint32_t z) const
    {
        return points[static_cast<std::size_t>(z) * size + x];
    }
};

/// @brief How many points a map of ground @p width metres wide has along a side
/// to put them nearest to @p spacing metres apart, counted in doublings.
[[nodiscard]] uint32_t GroundMapSizeFor(float width, float spacing);

/// @brief The materials @p inputs give, spread over @p jobs' workers, or worked
/// out on this thread when it is null. The same either way.
/// @pre The heightmap is not null.
[[nodiscard]] GroundMap BuildGroundMap(const GroundInputs &inputs, Core::JobSystem *jobs);

} // namespace Assisi::Geometry
