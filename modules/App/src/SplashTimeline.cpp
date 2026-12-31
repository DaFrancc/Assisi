/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/SplashTimeline.hpp>

#include <algorithm>
#include <utility>

namespace Assisi::App
{

SplashTimeline::SplashTimeline(std::vector<double> seconds) : _seconds(std::move(seconds))
{
    Advance(0.0);
}

void SplashTimeline::Advance(double seconds)
{
    _shownFor += seconds;
    // What is left over goes to the next screen, so a slow frame does not make
    // the whole sequence longer.
    while (!IsDone() && _shownFor >= _seconds[_current])
    {
        _shownFor -= std::max(_seconds[_current], 0.0);
        ++_current;
    }
}

void SplashTimeline::Skip()
{
    if (IsDone())
    {
        return;
    }
    ++_current;
    _shownFor = 0.0;
    Advance(0.0);
}

std::size_t SplashTimeline::Current() const
{
    return _seconds.empty() ? 0 : std::min(_current, _seconds.size() - 1);
}

float SplashTimeline::Opacity() const
{
    if (IsDone())
    {
        return 0.f;
    }
    const double length = _seconds[_current];
    const double fade = std::min(kFadeSeconds, length / 2.0);
    const double fromAnEnd = std::min(_shownFor, length - _shownFor);
    return static_cast<float>(std::clamp(fromAnEnd / fade, 0.0, 1.0));
}

float CurtainOpacity(double position, double seconds, CurtainStart start)
{
    // The least that is drawn, and too little to be seen.
    constexpr double kBarely = 1.0 / 512.0;
    const double left = seconds + SplashTimeline::kFadeSeconds - position;
    if (left <= 0.0)
    {
        return 0.f;
    }
    const double fadedIn = start == CurtainStart::FadeIn ? position / SplashTimeline::kFadeSeconds : 1.0;
    return static_cast<float>(std::clamp(std::min(fadedIn, left / SplashTimeline::kFadeSeconds), kBarely, 1.0));
}

} // namespace Assisi::App
