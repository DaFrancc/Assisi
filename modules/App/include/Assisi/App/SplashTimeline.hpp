/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file SplashTimeline.hpp
/// @brief Which of a list of screens is up, and how far it has faded in or out.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Assisi::App
{

/// @brief Plays a list of screens one after another, each for its own time.
class SplashTimeline
{
public:
    /// How long a screen takes to fade in, and again to fade out. A screen too
    /// short for both spends half its time on each.
    static constexpr double kFadeSeconds = 0.35;

    /// @param seconds  How long each screen is shown, in order. One of no time,
    ///                 or less, is passed over.
    explicit SplashTimeline(std::vector<double> seconds);

    /// @brief Moves on by @p seconds, over as many screens as that covers.
    void Advance(double seconds);

    /// @brief Ends the screen that is up, going on to the next at once.
    void Skip();

    /// @brief Whether the last screen's time is up. True at once for no screens.
    [[nodiscard]] bool IsDone() const { return _current >= _seconds.size(); }

    /// @brief Which screen is up. The last one still, once done; zero for none.
    [[nodiscard]] std::size_t Current() const;

    /// @brief How much of the screen shows, from 0 to 1.
    [[nodiscard]] float Opacity() const;

private:
    std::vector<double> _seconds;
    std::size_t _current = 0;
    double _shownFor = 0.0;
};

/// @brief How a movie that plays between two windows blends into each.
enum class CurtainStart : std::uint8_t
{
    AtOnce, ///< A movie that is see-through itself where it has nothing to show.
    FadeIn,
    Count_
};

/// @brief How much shows of a movie that plays once over everything, at
/// @p position of its @p seconds, both in seconds: after its end the last picture
/// fades out over SplashTimeline::kFadeSeconds. Only then is it zero, since what
/// is not drawn does not play.
[[nodiscard]] float CurtainOpacity(double position, double seconds, CurtainStart start);

} // namespace Assisi::App
