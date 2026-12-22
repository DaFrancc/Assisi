/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Speakers.hpp
/// @brief What the player listens on: the mode they choose, and the speakers a
///        device then plays through.

#include <cstdint>
#include <optional>
#include <string_view>

namespace Assisi::Audio
{

/// @brief What the player chose to hear through.
enum class SpeakerMode : std::uint8_t
{
    Mono,     ///< Everything the same in both ears.
    Stereo,   ///< Left and right, whatever the device has.
    Surround, ///< Every speaker of a 5.1 or 7.1 device, and stereo on any other.
    Count_,
};

/// @brief The speakers a device is played through, in the order of their
///        channels in a frame. A 5.1 device's surround pair is its BackLeft and
///        BackRight, so it has the first six.
enum class Speaker : std::uint8_t
{
    FrontLeft,
    FrontRight,
    Centre,
    Subwoofer,
    BackLeft,
    BackRight,
    SideLeft,
    SideRight,
    Count_,
};

inline constexpr std::uint32_t kMaxSpeakers = static_cast<std::uint32_t>(Speaker::Count_);

/// @brief The speakers an open device plays through.
enum class SpeakerLayout : std::uint8_t
{
    Mono, ///< Two channels that are always the same.
    Stereo,
    Surround51,
    Surround71,
    Count_,
};

/// @brief How many samples a frame for @p layout holds.
[[nodiscard]] constexpr std::uint32_t ChannelsOf(SpeakerLayout layout) noexcept
{
    switch (layout)
    {
    case SpeakerLayout::Surround51:
        return static_cast<std::uint32_t>(Speaker::SideLeft);
    case SpeakerLayout::Surround71:
        return kMaxSpeakers;
    case SpeakerLayout::Mono:
    case SpeakerLayout::Stereo:
    case SpeakerLayout::Count_:
        break;
    }
    return static_cast<std::uint32_t>(Speaker::Centre);
}

/// @brief The layout @p mode plays a device of @p deviceChannels in. A device
///        that does not say how many it has gives 0, and is played in stereo.
[[nodiscard]] constexpr SpeakerLayout LayoutFor(SpeakerMode mode, std::uint32_t deviceChannels) noexcept
{
    if (mode == SpeakerMode::Mono)
    {
        return SpeakerLayout::Mono;
    }
    if (mode == SpeakerMode::Surround)
    {
        if (deviceChannels >= ChannelsOf(SpeakerLayout::Surround71))
        {
            return SpeakerLayout::Surround71;
        }
        if (deviceChannels >= ChannelsOf(SpeakerLayout::Surround51))
        {
            return SpeakerLayout::Surround51;
        }
    }
    return SpeakerLayout::Stereo;
}

/// @brief The fullest mode a device of @p deviceChannels can play, or empty for
///        one that gives 0, not saying how many it has.
[[nodiscard]] constexpr std::optional<SpeakerMode> FullestModeFor(std::uint32_t deviceChannels) noexcept
{
    if (deviceChannels == 0)
    {
        return std::nullopt;
    }
    if (deviceChannels == 1)
    {
        return SpeakerMode::Mono;
    }
    const bool surrounds = LayoutFor(SpeakerMode::Surround, deviceChannels) != SpeakerLayout::Stereo;
    return surrounds ? SpeakerMode::Surround : SpeakerMode::Stereo;
}

/// @brief @p layout as a log line names it.
[[nodiscard]] constexpr std::string_view ToString(SpeakerLayout layout) noexcept
{
    switch (layout)
    {
    case SpeakerLayout::Mono:
        return "mono";
    case SpeakerLayout::Stereo:
        return "stereo";
    case SpeakerLayout::Surround51:
        return "5.1 surround";
    case SpeakerLayout::Surround71:
        return "7.1 surround";
    case SpeakerLayout::Count_:
        break;
    }
    return "unknown";
}

} // namespace Assisi::Audio
