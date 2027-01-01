/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file LevelLoadStatus.hpp
/// @brief How far a level loading in the background has come.

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace Assisi::App
{

/// @brief The steps of loading a level in the background, in order.
enum class LevelLoadStep : std::uint8_t
{
    Reading, ///< Its file.
    Physics, ///< Building what is solid in it.
    Assets,  ///< Its meshes, materials and textures.
    Ground,  ///< Nothing but its ground is still being built.
    Ready,   ///< It can be entered whole, or has failed to load.
    Count_
};

struct LevelLoadStatus
{
    /// Assets that have loaded, of those asked for so far: a mesh asks for its
    /// materials once it has loaded, so the second number grows too.
    std::size_t loaded = 0;
    std::size_t asked = 0;
    /// Of the whole load, from 0 to 1. A rough guide.
    float progress = 0.f;
    LevelLoadStep step = LevelLoadStep::Reading;
};

/// @brief Counts the loads that were started and have ended, from how many are
/// under way at a time.
class LoadTally
{
  public:
    void Note(std::size_t underWay)
    {
        _asked += underWay - std::min(underWay, _underWay);
        _underWay = underWay;
    }

    [[nodiscard]] std::size_t Asked() const { return _asked; }
    [[nodiscard]] std::size_t Loaded() const { return _asked - _underWay; }
    /// @brief How many of those asked for have loaded, from 0 to 1. 1 for none.
    [[nodiscard]] float Fraction() const
    {
        return _asked == 0 ? 1.f : static_cast<float>(Loaded()) / static_cast<float>(_asked);
    }

  private:
    std::size_t _asked = 0;
    std::size_t _underWay = 0;
};

} // namespace Assisi::App
