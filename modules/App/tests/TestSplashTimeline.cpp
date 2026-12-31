/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <doctest/doctest.h>

#include <Assisi/App/SplashTimeline.hpp>

using Assisi::App::CurtainOpacity;
using Assisi::App::CurtainStart;
using Assisi::App::SplashTimeline;

namespace
{

constexpr double kFade = SplashTimeline::kFadeSeconds;

} // namespace

TEST_CASE("SplashTimeline: each screen is up for its own time, in order")
{
    SplashTimeline timeline({2.0, 3.0});
    CHECK(timeline.Current() == 0);

    timeline.Advance(1.9);
    CHECK(timeline.Current() == 0);
    timeline.Advance(0.2);
    CHECK(timeline.Current() == 1);
    CHECK_FALSE(timeline.IsDone());

    timeline.Advance(2.8);
    CHECK_FALSE(timeline.IsDone());
    timeline.Advance(0.2);
    CHECK(timeline.IsDone());
}

TEST_CASE("SplashTimeline: time left over from one screen counts towards the next")
{
    SplashTimeline timeline({1.0, 1.0, 1.0});
    timeline.Advance(2.5);
    CHECK(timeline.Current() == 2);
    timeline.Advance(0.6);
    CHECK(timeline.IsDone());
}

TEST_CASE("SplashTimeline: the last screen stays the current one once its time is up")
{
    SplashTimeline timeline({1.0, 1.0});
    timeline.Advance(100.0);
    CHECK(timeline.IsDone());
    CHECK(timeline.Current() == 1);
}

TEST_CASE("SplashTimeline: no screens is done at once")
{
    SplashTimeline timeline({});
    CHECK(timeline.IsDone());
    CHECK(timeline.Current() == 0);
    CHECK(timeline.Opacity() == 0.f);
    timeline.Skip();
    timeline.Advance(1.0);
    CHECK(timeline.IsDone());
}

TEST_CASE("SplashTimeline: a screen of no time is passed over")
{
    SplashTimeline timeline({0.0, 1.0, -5.0, 1.0});
    CHECK(timeline.Current() == 1);
    timeline.Advance(1.5);
    CHECK(timeline.Current() == 3);
    timeline.Advance(0.6);
    CHECK(timeline.IsDone());
}

TEST_CASE("SplashTimeline: skipping goes to the start of the next screen")
{
    SplashTimeline timeline({5.0, 5.0});
    timeline.Advance(3.0);
    timeline.Skip();
    CHECK(timeline.Current() == 1);
    CHECK(timeline.Opacity() == 0.f);

    timeline.Advance(4.9);
    CHECK_FALSE(timeline.IsDone());
    timeline.Skip();
    CHECK(timeline.IsDone());
}

TEST_CASE("SplashTimeline: a screen fades in and out")
{
    SplashTimeline timeline({4.0});
    CHECK(timeline.Opacity() == 0.f);
    timeline.Advance(kFade / 2.0);
    CHECK(timeline.Opacity() == doctest::Approx(0.5));
    timeline.Advance(kFade);
    CHECK(timeline.Opacity() == 1.f);
    timeline.Advance(4.0 - 2.0 * kFade);
    CHECK(timeline.Opacity() == doctest::Approx(0.5));
    timeline.Advance(kFade);
    CHECK(timeline.Opacity() == 0.f);
}

TEST_CASE("SplashTimeline: a screen too short for both fades still shows whole in the middle")
{
    SplashTimeline timeline({0.2});
    timeline.Advance(0.05);
    CHECK(timeline.Opacity() == doctest::Approx(0.5));
    timeline.Advance(0.05);
    CHECK(timeline.Opacity() == doctest::Approx(1.0));
}

TEST_CASE("Curtain: a see-through movie shows at once and fades out after its end")
{
    constexpr double kLength = 2.0;
    const CurtainStart start = CurtainStart::AtOnce;
    CHECK(CurtainOpacity(0.0, kLength, start) == 1.f);
    CHECK(CurtainOpacity(kLength, kLength, start) == doctest::Approx(1.0));
    CHECK(CurtainOpacity(kLength + kFade / 2.0, kLength, start) == doctest::Approx(0.5));
    CHECK(CurtainOpacity(kLength + kFade, kLength, start) == 0.f);
    CHECK(CurtainOpacity(kLength + 10.0, kLength, start) == 0.f);
}

TEST_CASE("Curtain: a video fades in from the start, and is drawn from the start so that it plays")
{
    constexpr double kLength = 2.0;
    const CurtainStart start = CurtainStart::FadeIn;
    CHECK(CurtainOpacity(0.0, kLength, start) > 0.f);
    CHECK(CurtainOpacity(0.0, kLength, start) < 0.01f);
    CHECK(CurtainOpacity(kFade / 2.0, kLength, start) == doctest::Approx(0.5));
    CHECK(CurtainOpacity(kFade, kLength, start) == doctest::Approx(1.0));
    CHECK(CurtainOpacity(kLength + kFade / 2.0, kLength, start) == doctest::Approx(0.5));
}
