/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Geometry/GroundRules.hpp>

#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/Math/GLM.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace Assisi::Geometry
{

namespace
{

/// Rows of the map one job works out.
constexpr uint32_t kRowsPerJob = 16u;

/// A share smaller than this is too little to store, so nothing under what
/// covers it is looked at.
constexpr float kLeastShare = 1.0f / 512.0f;

/// What a share of one is stored as.
constexpr float kStoredShareMax = 255.0f;

/// Points a change is spread over at least. One that fell between two points
/// would follow their rows and columns like a staircase.
constexpr float kLeastWidthPoints = 2.0f;

/// A border's bends are this many times as long as they are deep, and a second
/// set half as long and half as deep roughens them.
constexpr float kWanderLength = 3.0f;
constexpr float kWanderDetail = 0.5f;

/// Scrambles a lattice point into a value with no pattern to the eye.
constexpr uint32_t kHashX = 0x8DA6B343u;
constexpr uint32_t kHashZ = 0xD8163841u;
constexpr uint32_t kHashMix = 0x5BD1E995u;
constexpr uint32_t kHashShift = 15u;
constexpr float kHashRange = 4294967295.0f;

/// The cell AreaField::nearest holds where the mask has only one region.
constexpr uint16_t kNoCell = 0xFFFFu;

/// Which region each cell of the area mask is in, and the nearest cell to it
/// that is in another.
struct AreaField
{
    std::vector<uint16_t> regions;
    std::vector<glm::u16vec2> nearest;
    uint32_t size = 0u;
    /// Metres along a cell's side.
    float cell = 1.0f;

    [[nodiscard]] std::size_t IndexOf(uint32_t x, uint32_t z) const { return static_cast<std::size_t>(z) * size + x; }
};

struct RegionShare
{
    float share = 0.0f;
    uint16_t region = 0u;
};

/// The regions a point can be in at once: two areas and the strip between them.
constexpr std::size_t kMostRegions = 3u;
using RegionShares = std::array<RegionShare, kMostRegions>;

/// The rules for one region, or for all, first to last.
using RuleList = std::vector<GroundRule>;

/// Where on the ground a point is, and how it lies.
struct Spot
{
    /// Metres from the north-west corner.
    glm::vec2 place{0.0f};
    float height = 0.0f;
    float slopeDegrees = 0.0f;
};

/// 0 a half of @p width before zero, 1 a half past it, and smooth between.
float Rise(float distance, float width)
{
    if (width <= 0.0f)
    {
        return distance >= 0.0f ? 1.0f : 0.0f;
    }
    const float along = std::clamp(distance / width + 0.5f, 0.0f, 1.0f);
    return along * along * (3.0f - 2.0f * along);
}

float ShareWithin(const GroundRange &range, float value)
{
    return Rise(value - range.low, range.fade) * Rise(range.high - value, range.fade);
}

/// -1 to 1, the same every time for a lattice point.
float LatticeValue(int32_t x, int32_t z)
{
    uint32_t hash = static_cast<uint32_t>(x) * kHashX ^ static_cast<uint32_t>(z) * kHashZ;
    hash = (hash ^ (hash >> kHashShift)) * kHashMix;
    hash ^= hash >> kHashShift;
    return static_cast<float>(hash) / kHashRange * 2.0f - 1.0f;
}

/// Smooth hills and hollows from -1 to 1, about two lattice steps from one to
/// the next.
float SmoothNoise(glm::vec2 at)
{
    const glm::vec2 low = glm::floor(at);
    const glm::vec2 part = at - low;
    const glm::vec2 eased = part * part * (3.0f - 2.0f * part);
    const int32_t x = static_cast<int32_t>(low.x);
    const int32_t z = static_cast<int32_t>(low.y);
    const float north = glm::mix(LatticeValue(x, z), LatticeValue(x + 1, z), eased.x);
    const float south = glm::mix(LatticeValue(x, z + 1), LatticeValue(x + 1, z + 1), eased.x);
    return glm::mix(north, south, eased.y);
}

/// Metres a border that wanders by @p wander is moved at @p place.
float WanderAt(glm::vec2 place, float wander)
{
    if (wander <= 0.0f)
    {
        return 0.0f;
    }
    const glm::vec2 at = place / (wander * kWanderLength);
    const float bends = SmoothNoise(at) + kWanderDetail * SmoothNoise(at / kWanderDetail);
    return wander * bends / (1.0f + kWanderDetail);
}

/// Takes @p candidate as the nearest cell of another region to (@p x, @p z) if
/// it is nearer than the one kept.
void OfferCell(AreaField &field, glm::ivec2 at, glm::u16vec2 candidate)
{
    if (candidate.x == kNoCell)
    {
        return;
    }
    glm::u16vec2 &kept = field.nearest[field.IndexOf(static_cast<uint32_t>(at.x), static_cast<uint32_t>(at.y))];
    const glm::i64vec2 toNew = glm::i64vec2(candidate) - glm::i64vec2(at);
    const glm::i64vec2 toKept = glm::i64vec2(kept) - glm::i64vec2(at);
    if (kept.x == kNoCell || toNew.x * toNew.x + toNew.y * toNew.y < toKept.x * toKept.x + toKept.y * toKept.y)
    {
        kept = candidate;
    }
}

/// Learns from the cell @p step away: itself when it is in another region, or
/// the nearest one it knows of when it is in the same.
void LearnFrom(AreaField &field, glm::ivec2 at, glm::ivec2 step)
{
    const glm::ivec2 beside = at + step;
    const int32_t size = static_cast<int32_t>(field.size);
    if (beside.x < 0 || beside.y < 0 || beside.x >= size || beside.y >= size)
    {
        return;
    }
    const std::size_t here = field.IndexOf(static_cast<uint32_t>(at.x), static_cast<uint32_t>(at.y));
    const std::size_t there = field.IndexOf(static_cast<uint32_t>(beside.x), static_cast<uint32_t>(beside.y));
    OfferCell(field, at, field.regions[here] != field.regions[there] ? glm::u16vec2(beside) : field.nearest[there]);
}

/// Fills `nearest` in one sweep down and one up, each going along every row
/// both ways, so what a cell knows reaches all the cells around it.
void FindNearest(AreaField &field)
{
    const int32_t size = static_cast<int32_t>(field.size);
    for (const int32_t way : {1, -1})
    {
        for (int32_t row = 0; row < size; ++row)
        {
            const int32_t z = way > 0 ? row : size - 1 - row;
            for (int32_t column = 0; column < size; ++column)
            {
                const int32_t x = way > 0 ? column : size - 1 - column;
                LearnFrom(field, glm::ivec2(x, z), glm::ivec2(-way, 0));
                LearnFrom(field, glm::ivec2(x, z), glm::ivec2(0, -way));
            }
            for (int32_t column = size - 1; column >= 0; --column)
            {
                const int32_t x = way > 0 ? column : size - 1 - column;
                LearnFrom(field, glm::ivec2(x, z), glm::ivec2(way, 0));
            }
        }
    }
}

/// Null when all the ground is one region.
std::unique_ptr<const AreaField> MakeAreaField(const GroundInputs &inputs)
{
    if (inputs.areas == nullptr || inputs.rules.areaRegions < 2u)
    {
        return nullptr;
    }
    std::unique_ptr<AreaField> field = std::make_unique<AreaField>();
    field->size = inputs.areas->size;
    field->cell = inputs.width / static_cast<float>(field->size);
    field->regions.reserve(inputs.areas->greys.size());
    for (const uint8_t grey : inputs.areas->greys)
    {
        field->regions.push_back(inputs.rules.regionOfGrey[grey]);
    }
    field->nearest.assign(field->regions.size(), glm::u16vec2(kNoCell));
    FindNearest(*field);
    return field;
}

/// The regions at @p place, by how much of it is in each. No border is narrower
/// than @p leastWidth metres.
RegionShares RegionsAt(const AreaField &field, const GroundRules &rules, glm::vec2 place, float leastWidth)
{
    const glm::uvec2 cell =
        glm::min(glm::uvec2(glm::max(place / field.cell, glm::vec2(0.0f))), glm::uvec2(field.size - 1u));
    const std::size_t index = field.IndexOf(cell.x, cell.y);
    const uint16_t own = field.regions[index];
    const glm::u16vec2 nearest = field.nearest[index];
    RegionShares shares{RegionShare{.share = 1.0f, .region = own}, RegionShare{}, RegionShare{}};
    if (nearest.x == kNoCell)
    {
        return shares;
    }
    const uint16_t other = field.regions[field.IndexOf(nearest.x, nearest.y)];
    const GroundBorder &border = rules.borders[static_cast<std::size_t>(own) * rules.areaRegions + other];

    const glm::vec2 corner = glm::vec2(nearest) * field.cell;
    const float distance = glm::length(place - glm::clamp(place, corner, corner + field.cell));
    // Measured into the lower-numbered of the two from either side, so the
    // border wanders as one line.
    const float into = (own < other ? distance : -distance) + WanderAt(place, border.edge.wander);
    const float reach = border.strip != kNoGroundStrip ? border.stripReach : 0.0f;
    const float width = std::max(border.edge.width, leastWidth);
    const float lower = Rise(into - reach, width);
    const float higher = border.strip != kNoGroundStrip ? Rise(-into - reach, width) : 1.0f - lower;
    shares[0] = RegionShare{.share = lower, .region = std::min(own, other)};
    shares[1] = RegionShare{.share = higher, .region = std::max(own, other)};
    if (border.strip != kNoGroundStrip)
    {
        shares[2] = RegionShare{.share = std::max(1.0f - lower - higher, 0.0f), .region = border.strip};
    }
    return shares;
}

/// A mask's grey at @p along, from 0 to 1 across it, smooth between the middles
/// of its cells.
float MaskAt(const GroundMask &mask, glm::vec2 along)
{
    const float last = static_cast<float>(mask.size - 1u);
    const glm::vec2 at = glm::clamp(along * static_cast<float>(mask.size) - 0.5f, glm::vec2(0.0f), glm::vec2(last));
    const glm::uvec2 low(at);
    const glm::uvec2 high = glm::min(low + 1u, glm::uvec2(mask.size - 1u));
    const glm::vec2 part = at - glm::vec2(low);
    const float north = glm::mix(static_cast<float>(mask.At(low.x, low.y)), static_cast<float>(mask.At(high.x, low.y)),
                                 part.x);
    const float south = glm::mix(static_cast<float>(mask.At(low.x, high.y)),
                                 static_cast<float>(mask.At(high.x, high.y)), part.x);
    return glm::mix(north, south, part.y) / kGroundMaskWhite;
}

/// The stored height at @p at, counted along the heightmap.
float HeightAt(const Heightmap &heightmap, glm::vec2 at)
{
    const float last = static_cast<float>(heightmap.size - 1u);
    const glm::vec2 within = glm::clamp(at, glm::vec2(0.0f), glm::vec2(last));
    const glm::uvec2 low(within);
    const glm::uvec2 high = glm::min(low + 1u, glm::uvec2(heightmap.size - 1u));
    const glm::vec2 part = within - glm::vec2(low);
    const float north = glm::mix(static_cast<float>(heightmap.At(low.x, low.y)),
                                 static_cast<float>(heightmap.At(high.x, low.y)), part.x);
    const float south = glm::mix(static_cast<float>(heightmap.At(low.x, high.y)),
                                 static_cast<float>(heightmap.At(high.x, high.y)), part.x);
    return glm::mix(north, south, part.y);
}

/// How much of each material is at one point. Kept between points, since there
/// are 256 to clear and a point has a few.
class MaterialShares
{
  public:
    void Add(uint8_t material, float share)
    {
        if (share <= 0.0f)
        {
            return;
        }
        if (_shares[material] == 0.0f)
        {
            _present.push_back(material);
        }
        _shares[material] += share;
    }

    /// The two there is most of, and forgets them all.
    [[nodiscard]] GroundPoint TakeStrongest()
    {
        float firstShare = 0.0f;
        float secondShare = 0.0f;
        GroundPoint point;
        for (const uint8_t material : _present)
        {
            const float share = std::exchange(_shares[material], 0.0f);
            if (share > firstShare)
            {
                point.second = point.first;
                secondShare = firstShare;
                point.first = material;
                firstShare = share;
            }
            else if (share > secondShare)
            {
                point.second = material;
                secondShare = share;
            }
        }
        _present.clear();
        if (secondShare > 0.0f)
        {
            point.secondShare =
                static_cast<uint8_t>(std::lround(secondShare / (firstShare + secondShare) * kStoredShareMax));
        }
        // Too little of a material to store is none of it. Naming it all the
        // same would have the shader weigh a material that never shows.
        if (point.secondShare == 0u)
        {
            point.second = point.first;
        }
        return point;
    }

  private:
    std::vector<uint8_t> _present;
    std::array<float, kMaxGroundMaterials> _shares{};
};

class GroundBuilder
{
  public:
    explicit GroundBuilder(const GroundInputs &inputs) : _inputs(inputs), _field(MakeAreaField(inputs))
    {
        for (const GroundRule &rule : inputs.rules.rules)
        {
            const bool masked = rule.mask != kNoGroundMask;
            if (masked && (rule.mask >= inputs.masks.size() || inputs.masks[rule.mask] == nullptr))
            {
                continue;
            }
            if (rule.region == kEveryRegion)
            {
                _everywhere.push_back(rule);
                continue;
            }
            if (rule.region >= _ofRegion.size())
            {
                _ofRegion.resize(static_cast<std::size_t>(rule.region) + 1u);
            }
            _ofRegion[rule.region].push_back(rule);
        }
        _map.size = inputs.size;
        _map.points.resize(static_cast<std::size_t>(inputs.size) * inputs.size);
        _spacing = inputs.width / static_cast<float>(inputs.size - 1u);
        _heightsPerMetre = static_cast<float>(inputs.heightmap->size - 1u) / inputs.width;
        _metresPerStored = inputs.heightRange / kHeightmapMaxHeight;
    }

    void BuildRows(uint32_t begin, uint32_t end)
    {
        MaterialShares shares;
        for (uint32_t z = begin; z < end; ++z)
        {
            for (uint32_t x = 0; x < _map.size; ++x)
            {
                const Spot spot = SpotAt(glm::vec2(static_cast<float>(x), static_cast<float>(z)) * _spacing);
                Gather(spot, shares);
                _map.points[static_cast<std::size_t>(z) * _map.size + x] = shares.TakeStrongest();
            }
        }
    }

    [[nodiscard]] GroundMap Take() { return std::move(_map); }

  private:
    [[nodiscard]] Spot SpotAt(glm::vec2 place) const
    {
        const Heightmap &heightmap = *_inputs.heightmap;
        const glm::vec2 at = place * _heightsPerMetre;
        // Across as much ground as the coarser of the two grids can tell apart,
        // and less of it at the map's edge.
        const float reach = std::max(_spacing * _heightsPerMetre, 1.0f);
        const glm::vec2 last(static_cast<float>(heightmap.size - 1u));
        const glm::vec2 low = glm::max(at - reach, glm::vec2(0.0f));
        const glm::vec2 high = glm::min(at + reach, last);
        const glm::vec2 rise(HeightAt(heightmap, {high.x, at.y}) - HeightAt(heightmap, {low.x, at.y}),
                             HeightAt(heightmap, {at.x, high.y}) - HeightAt(heightmap, {at.x, low.y}));
        const glm::vec2 slope = rise * _metresPerStored / ((high - low) / _heightsPerMetre);
        return Spot{.place = place,
                    .height = _inputs.lowest + HeightAt(heightmap, at) * _metresPerStored,
                    .slopeDegrees = glm::degrees(std::atan(glm::length(slope)))};
    }

    /// Lays @p rules on @p share of the ground at @p spot, the last on top, and
    /// gives back how much of it they leave bare.
    [[nodiscard]] float Lay(std::span<const GroundRule> rules, const Spot &spot, float share,
                            MaterialShares &shares) const
    {
        for (std::size_t index = rules.size(); index > 0u && share > kLeastShare; --index)
        {
            const GroundRule &rule = rules[index - 1u];
            float covered = ShareWithin(rule.slope, spot.slopeDegrees) * ShareWithin(rule.height, spot.height);
            if (covered > 0.0f && rule.mask != kNoGroundMask)
            {
                covered *= MaskAt(*_inputs.masks[rule.mask], spot.place / _inputs.width);
            }
            shares.Add(rule.material, share * covered);
            share *= 1.0f - covered;
        }
        return share;
    }

    void Gather(const Spot &spot, MaterialShares &shares) const
    {
        const float bare = Lay(_everywhere, spot, 1.0f, shares);
        RegionShares regions{RegionShare{.share = 1.0f, .region = 0u}, RegionShare{}, RegionShare{}};
        if (_field != nullptr)
        {
            regions = RegionsAt(*_field, _inputs.rules, spot.place, kLeastWidthPoints * _spacing);
        }
        for (const RegionShare &region : regions)
        {
            if (region.region < _ofRegion.size())
            {
                (void)Lay(_ofRegion[region.region], spot, bare * region.share, shares);
            }
        }
    }

    const GroundInputs &_inputs;
    std::unique_ptr<const AreaField> _field;
    RuleList _everywhere;
    std::vector<RuleList> _ofRegion;
    GroundMap _map;
    /// Metres between the map's points.
    float _spacing = 1.0f;
    float _heightsPerMetre = 1.0f;
    float _metresPerStored = 0.0f;
};

} // namespace

uint32_t GroundMapSizeFor(float width, float spacing)
{
    const double steps = static_cast<double>(width) / static_cast<double>(spacing);
    const double doublings = std::round(std::log2(std::max(steps, 1.0)));
    const double most = static_cast<double>(kMaxGroundMapSize - 1u);
    return std::max(static_cast<uint32_t>(std::min(std::exp2(doublings), most)) + 1u, kMinGroundMapSize);
}

GroundMap BuildGroundMap(const GroundInputs &inputs, Core::JobSystem *jobs)
{
    GroundBuilder builder(inputs);
    if (jobs == nullptr)
    {
        builder.BuildRows(0u, inputs.size);
    }
    else
    {
        jobs->ParallelFor(inputs.size, kRowsPerJob,
                          [&builder](uint32_t begin, uint32_t end) { builder.BuildRows(begin, end); });
    }
    return builder.Take();
}

} // namespace Assisi::Geometry
