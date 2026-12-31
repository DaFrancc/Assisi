/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file MovieTracks.hpp
/// @brief A `.amov` file: a movie made of a video and a sound file, and how the
///        two are laid out in time. Read by the cook only.

#include <Assisi/Core/AssetPath.hpp>
#include <Assisi/Core/Reflect/Annotations.hpp>

#include <cstdint>
#include <string_view>

namespace Assisi::Movie
{

/// @brief What a file that lists a movie's tracks ends in.
inline constexpr std::string_view kMovieTracksExtension = ".amov";

/// @brief Which track the movie lasts as long as, the time before that track
/// starts included.
AENUM()
enum class MovieLength : std::uint8_t
{
    Video,
    Audio,
    Longest, ///< Whichever of the two ends last.
    Count_
};

/// @brief What a track does when it is not as long as the movie. One that is
/// longer is cut off where the movie ends, unless it is stretched.
AENUM()
enum class TrackFit : std::uint8_t
{
    /// Plays once. The video then holds its last picture, and the sound is silent.
    Once,

    /// Plays over and over.
    Loop,

    /// Plays slower or faster, to end when the movie does. A slower sound is also
    /// lower, and a faster one higher.
    Stretch,
    Count_
};

/// @brief A movie's video, its sound, and when each plays.
AASSET()
struct MovieTracks
{
    /// A `.gif`, `.webp` or `.mpg`. A video's own sound is not heard.
    AFIELD() Assisi::Core::AssetPath video;

    /// An `.ogg`, `.flac` or `.wav`.
    AFIELD() Assisi::Core::AssetPath audio;

    /// How long into the movie the video starts, in seconds. Its first picture is
    /// up until then.
    AFIELD() float videoStart = 0.f;

    /// How long into the movie the sound starts, in seconds.
    AFIELD() float audioStart = 0.f;

    AFIELD() MovieLength length = MovieLength::Video;
    AFIELD() TrackFit videoFit = TrackFit::Once;
    AFIELD() TrackFit audioFit = TrackFit::Once;
};

} // namespace Assisi::Movie
