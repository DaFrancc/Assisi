/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/GroundCacheGrid.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace Assisi::Render
{
namespace
{

/// What a level holds with the camera at @p place.
GroundTexels Reach(glm::dvec2 place, uint32_t level)
{
    const glm::dvec2 step = place / (GroundCacheTexel(level) * static_cast<double>(kGroundCacheStep));
    const glm::ivec2 middle = glm::ivec2(glm::floor(step + 0.5)) * kGroundCacheStep;
    return GroundTexels{.low = middle - kGroundCacheSize / 2, .high = middle + kGroundCacheSize / 2};
}

/// The square in the middle of @p reach with at most @p most texels.
GroundTexels Middle(const GroundTexels &reach, int64_t most)
{
    const int32_t steps = static_cast<int32_t>(std::sqrt(static_cast<double>(most))) / kGroundCacheStep;
    const int32_t half = std::min(steps * kGroundCacheStep, kGroundCacheSize) / 2;
    const glm::ivec2 middle = (reach.low + reach.high) / 2;
    return GroundTexels{.low = middle - half, .high = middle + half};
}

/// The strip that brings @p painted closest to @p reach along @p axis, on its low
/// side or its high, with at most @p most texels; empty where it is there.
GroundTexels Strip(const GroundTexels &painted, const GroundTexels &reach, int32_t axis, bool low, int64_t most)
{
    const int32_t across = painted.high[1 - axis] - painted.low[1 - axis];
    const int32_t missing = low ? painted.low[axis] - reach.low[axis] : reach.high[axis] - painted.high[axis];
    const int32_t room = static_cast<int32_t>(std::min<int64_t>(missing, most / across));
    const int32_t rows = room / kGroundCacheBlock * kGroundCacheBlock;
    GroundTexels strip = painted;
    if (low)
    {
        strip.high[axis] = painted.low[axis];
        strip.low[axis] = strip.high[axis] - rows;
    }
    else
    {
        strip.low[axis] = painted.high[axis];
        strip.high[axis] = strip.low[axis] + rows;
    }
    return strip;
}

GroundTexels Joined(const GroundTexels &one, const GroundTexels &other)
{
    return GroundTexels{.low = glm::min(one.low, other.low), .high = glm::max(one.high, other.high)};
}

} // namespace

void GroundCacheGrid::Follow(glm::dvec2 place, std::vector<GroundPainting> &paintings)
{
    std::array<GroundTexels, kGroundCacheLevels> reaches;
    for (uint32_t level = 0; level < kGroundCacheLevels; ++level)
    {
        // What fell out of reach is where the texels that came into it go.
        reaches[level] = Reach(place, level);
        _painted[level].low = glm::max(_painted[level].low, reaches[level].low);
        _painted[level].high = glm::min(_painted[level].high, reaches[level].high);
        if (_painted[level].Empty())
        {
            _painted[level] = GroundTexels{};
        }
    }
    _filling = _filling || _painted.back().Empty();
    int64_t most = _filling ? kGroundCacheFillTexels : kGroundCacheMovingTexels;
    for (uint32_t level = kGroundCacheLevels; level > 0u; --level)
    {
        most -= Grow(level - 1u, reaches[level - 1u], most, paintings);
    }
    _whole = _painted == reaches;
    _filling = _filling && !_whole;
}

int64_t GroundCacheGrid::Grow(uint32_t level, const GroundTexels &reach, int64_t most,
                              std::vector<GroundPainting> &paintings)
{
    GroundTexels &painted = _painted[level];
    int64_t spent = 0;
    if (painted.Empty())
    {
        const GroundTexels middle = Middle(reach, most);
        if (middle.Empty())
        {
            return spent;
        }
        painted = middle;
        spent += middle.Count();
        paintings.push_back(GroundPainting{.texels = middle, .level = level});
    }
    for (const int32_t axis : {0, 1})
    {
        for (const bool low : {true, false})
        {
            const GroundTexels strip = Strip(painted, reach, axis, low, most - spent);
            if (!strip.Empty())
            {
                painted = Joined(painted, strip);
                spent += strip.Count();
                paintings.push_back(GroundPainting{.texels = strip, .level = level});
            }
        }
    }
    return spent;
}

} // namespace Assisi::Render
