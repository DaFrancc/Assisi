/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Runtime/TerrainRules.hpp>

#include <Assisi/Core/Logger.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <utility>

namespace Assisi::Runtime
{
namespace
{

using ECS::TerrainEdge;
using ECS::TerrainValue;

/// The steep material's slope and fade: grass gives way to rock about where
/// soil stops holding.
constexpr float kSteepFromDegrees = 35.f;
constexpr float kSteepFadeDegrees = 10.f;

constexpr std::size_t kEdgeCount = static_cast<std::size_t>(TerrainEdge::Count_);
constexpr std::array<Geometry::GroundEdge, kEdgeCount> kEdges{
    Geometry::GroundEdge{.width = 10.f, .wander = 10.f}, // Soft
    Geometry::GroundEdge{.width = 0.f, .wander = 1.5f},  // Hard
    Geometry::GroundEdge{.width = 40.f, .wander = 25.f}, // Wide
};

/// What covers a region, wherever it was set: on the terrain, an area or a
/// border.
struct Cover
{
    Core::AssetId flat;
    Core::AssetId steep;
    std::span<const ECS::TerrainLayer> layers;
    std::span<const ECS::TerrainChange> changes;
    TerrainEdge edge = TerrainEdge::Soft;
};

Geometry::GroundEdge EdgeOf(const Cover &cover)
{
    return Geometry::GroundEdge{
        .width = std::max(TerrainValueOf(TerrainValue::EdgeWidth, cover.edge, cover.changes), 0.f),
        .wander = std::max(TerrainValueOf(TerrainValue::EdgeWander, cover.edge, cover.changes), 0.f)};
}

/// The harder of two edges: where areas meet, one that asks for a sharp line
/// gets it.
Geometry::GroundEdge HarderOf(const Geometry::GroundEdge &first, const Geometry::GroundEdge &second)
{
    return second.width < first.width ? second : first;
}

class RuleWriter
{
  public:
    explicit RuleWriter(const ECS::Terrain &terrain) : _terrain(terrain) {}

    TerrainSetup Write()
    {
        const Cover ground{.flat = _terrain.material,
                           .steep = _terrain.steepMaterial,
                           .layers = _terrain.layers,
                           .changes = _terrain.changes,
                           .edge = _terrain.edge};
        AddRegion(ground);
        if (!_terrain.areaMap.IsNil())
        {
            for (const ECS::TerrainArea &area : _terrain.areas)
            {
                AddArea(area, ground);
            }
        }
        _setup.rules.areaRegions = _regions;
        AddOwnBorders();
        for (const ECS::TerrainBorder &border : _terrain.borders)
        {
            ReplaceBorder(border);
        }
        for (const ECS::TerrainPaint &paint : _terrain.paint)
        {
            AddPaint(paint);
        }
        if (_tooMany)
        {
            Core::Log::Warn("Terrain: more than {} materials; the last ones are left out.",
                            Geometry::kMaxGroundMaterials);
        }
        return std::move(_setup);
    }

  private:
    /// The number @p material goes by, or nothing when there is none left.
    std::optional<uint8_t> NumberOf(Core::AssetId material)
    {
        const std::vector<Core::AssetId>::iterator found = std::ranges::find(_setup.materials, material);
        if (found == _setup.materials.end())
        {
            if (_setup.materials.size() == Geometry::kMaxGroundMaterials)
            {
                _tooMany = true;
                return std::nullopt;
            }
            _setup.materials.push_back(material);
            return static_cast<uint8_t>(_setup.materials.size() - 1u);
        }
        return static_cast<uint8_t>(std::distance(_setup.materials.begin(), found));
    }

    void AddRule(Core::AssetId material, Geometry::GroundRule rule)
    {
        if (const std::optional<uint8_t> number = NumberOf(material); number.has_value())
        {
            rule.material = *number;
            _setup.rules.rules.push_back(rule);
        }
    }

    /// Writes the rules @p cover asks for, for a region of their own.
    uint16_t AddRegion(const Cover &cover)
    {
        const uint16_t region = _regions++;
        _edges.push_back(EdgeOf(cover));
        AddRule(cover.flat, Geometry::GroundRule{.region = region});
        if (!cover.steep.IsNil())
        {
            AddRule(cover.steep,
                    Geometry::GroundRule{
                        .slope = {.low = TerrainValueOf(TerrainValue::SteepFrom, cover.edge, cover.changes),
                                  .fade = TerrainValueOf(TerrainValue::SteepFade, cover.edge, cover.changes)},
                        .region = region});
        }
        for (const ECS::TerrainLayer &layer : cover.layers)
        {
            if (!layer.material.IsNil())
            {
                AddRule(layer.material, LayerRule(layer, region));
            }
        }
        return region;
    }

    static Geometry::GroundRule LayerRule(const ECS::TerrainLayer &layer, uint16_t region)
    {
        Geometry::GroundRule rule{
            .slope = {.low = layer.minSlope, .high = layer.maxSlope, .fade = layer.slopeFade},
            .height = {.low = layer.minHeight, .high = layer.maxHeight, .fade = layer.heightFade},
            .region = region};
        // An end no ground is past has nothing to fade toward, and fading there
        // would thin the layer on ground that lies right at it.
        if (layer.minSlope <= 0.f)
        {
            rule.slope.low = Geometry::GroundRange{}.low;
        }
        if (layer.maxSlope >= ECS::kSteepestTerrain)
        {
            rule.slope.high = Geometry::GroundRange{}.high;
        }
        return rule;
    }

    void AddArea(const ECS::TerrainArea &area, const Cover &ground)
    {
        const bool picked = !area.flatMaterial.IsNil() || !area.steepMaterial.IsNil();
        Cover cover{.flat = area.flatMaterial.IsNil() ? ground.flat : area.flatMaterial,
                    .steep = picked ? area.steepMaterial : ground.steep,
                    .layers = area.layers,
                    .changes = area.changes,
                    .edge = area.edge};
        if (!picked && area.layers.empty())
        {
            cover.layers = ground.layers;
        }
        _setup.rules.regionOfGrey[area.grey] = AddRegion(cover);
    }

    [[nodiscard]] Geometry::GroundBorder &BorderBetween(uint16_t first, uint16_t second)
    {
        return _setup.rules.borders[static_cast<std::size_t>(first) * _setup.rules.areaRegions + second];
    }

    void AddOwnBorders()
    {
        const uint16_t count = _setup.rules.areaRegions;
        _setup.rules.borders.resize(static_cast<std::size_t>(count) * count);
        for (uint16_t first = 0; first < count; ++first)
        {
            for (uint16_t second = 0; second < count; ++second)
            {
                BorderBetween(first, second).edge = HarderOf(_edges[first], _edges[second]);
            }
        }
    }

    void ReplaceBorder(const ECS::TerrainBorder &border)
    {
        const uint16_t first = _setup.rules.regionOfGrey[border.firstGrey];
        const uint16_t second = _setup.rules.regionOfGrey[border.secondGrey];
        if (first == second)
        {
            return;
        }
        const Cover cover{.flat = border.flatMaterial.IsNil() ? border.steepMaterial : border.flatMaterial,
                          .steep = border.steepMaterial,
                          .layers = border.layers,
                          .changes = border.changes,
                          .edge = border.edge};
        Geometry::GroundBorder written{.edge = EdgeOf(cover)};
        if (border.stripWidth > 0.f && !cover.flat.IsNil())
        {
            written.stripReach = 0.5f * border.stripWidth;
            written.strip = AddRegion(cover);
        }
        BorderBetween(first, second) = written;
        BorderBetween(second, first) = written;
    }

    void AddPaint(const ECS::TerrainPaint &paint)
    {
        if (paint.mask.IsNil() || paint.material.IsNil())
        {
            return;
        }
        const uint16_t mask = static_cast<uint16_t>(_setup.masks.size());
        _setup.masks.push_back(paint.mask);
        AddRule(paint.material, Geometry::GroundRule{.mask = mask});
    }

    const ECS::Terrain &_terrain;
    TerrainSetup _setup;
    /// Each region's own edge.
    std::vector<Geometry::GroundEdge> _edges;
    uint16_t _regions = 0u;
    bool _tooMany = false;
};

} // namespace

float PickedTerrainValue(TerrainValue what, TerrainEdge edge)
{
    const Geometry::GroundEdge &picked = kEdges[std::min(static_cast<std::size_t>(edge), kEdgeCount - 1u)];
    switch (what)
    {
    case TerrainValue::SteepFrom:
        return kSteepFromDegrees;
    case TerrainValue::SteepFade:
        return kSteepFadeDegrees;
    case TerrainValue::EdgeWidth:
        return picked.width;
    case TerrainValue::EdgeWander:
        return picked.wander;
    case TerrainValue::Count_:
        break;
    }
    return 0.f;
}

float TerrainValueOf(TerrainValue what, TerrainEdge edge, std::span<const ECS::TerrainChange> changes)
{
    float value = PickedTerrainValue(what, edge);
    for (const ECS::TerrainChange &change : changes)
    {
        value = change.what == what ? change.value : value;
    }
    return value;
}

TerrainSetup TerrainSetupOf(const ECS::Terrain &terrain)
{
    return RuleWriter(terrain).Write();
}

} // namespace Assisi::Runtime
