/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestMoviePlayer.cpp
/// @brief A player shows the picture due at the time it is given, starts over at
/// the end, and has its sound ready with its first picture.

#include "MovieTesting.hpp"

#include <Assisi/Movie/MoviePlayer.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <thread>
#include <vector>

using namespace Assisi;
using namespace Assisi::Movie::Testing;
using namespace std::chrono_literals;
using Clock = Movie::MoviePlayer::Clock;

namespace
{

/// How long the decoding thread is given before a test fails. Far more than it
/// takes, for a machine running every other test at once.
constexpr std::chrono::seconds kPatience{20};

/// How long no new picture comes up before a player has caught up. Far longer
/// than it takes to pass over a few late ones.
constexpr std::chrono::milliseconds kSettled{250};

constexpr std::uint8_t kSide = 2;

std::shared_ptr<const Movie::MovieFile> Shared(const std::vector<std::byte> &bytes)
{
    std::expected<Movie::MovieFile, Core::AssetError> movie = Movie::ReadMovie(bytes);
    REQUIRE(movie.has_value());
    return std::make_shared<const Movie::MovieFile>(std::move(*movie));
}

/// Red, green, then blue, a fifth of a second each.
std::shared_ptr<const Movie::MovieFile> ThreeColors()
{
    constexpr std::uint8_t kDelay = 20;
    std::vector<GifPicture> pictures;
    for (const GifColor color : {GifColor::Red, GifColor::Green, GifColor::Blue})
    {
        pictures.push_back(GifPicture{.color = color, .width = kSide, .height = kSide, .delay = kDelay});
    }
    return Shared(BuildGif(kSide, kSide, pictures));
}

/// Updates @p player at @p now, which does not move on, until what is due then
/// is @p color or patience runs out.
bool Shows(Movie::MoviePlayer &player, Clock::time_point now, const Rgba &color)
{
    const Clock::time_point giveUp = Clock::now() + kPatience;
    while (Clock::now() < giveUp)
    {
        (void)player.Update(now);
        if (player.Picture() != nullptr && PixelAt(*player.Picture(), 0, 0) == color)
        {
            return true;
        }
        std::this_thread::sleep_for(1ms);
    }
    return false;
}

/// Updates @p player at @p now, which does not move on, until it has caught up.
/// On the way it shows a late picture now and then, of any color.
bool Settles(Movie::MoviePlayer &player, Clock::time_point now)
{
    const Clock::time_point giveUp = Clock::now() + kPatience;
    Clock::time_point lastNew = Clock::now();
    while (Clock::now() < giveUp)
    {
        if (player.Update(now))
        {
            lastNew = Clock::now();
        }
        else if (Clock::now() - lastNew > kSettled)
        {
            return true;
        }
        std::this_thread::sleep_for(1ms);
    }
    return false;
}

} // namespace

TEST_CASE("Player: each picture comes up at its time and the movie starts over")
{
    Movie::MoviePlayer player{ThreeColors(), Movie::MovieSound::Play};
    const Clock::time_point start = Clock::now();
    REQUIRE(Shows(player, start, kRed));
    CHECK_FALSE(player.Update(start + 190ms));
    CHECK(PixelAt(*player.Picture(), 0, 0) == kRed);
    CHECK(Shows(player, start + 210ms, kGreen));
    CHECK(Shows(player, start + 410ms, kBlue));
    CHECK(Shows(player, start + 610ms, kRed));
    CHECK(Shows(player, start + 810ms, kGreen));
    CHECK(player.Sound() == nullptr);
}

TEST_CASE("Player: after a long wait it catches up with where the movie would be")
{
    Movie::MoviePlayer player{ThreeColors(), Movie::MovieSound::Play};
    const Clock::time_point start = Clock::now();
    REQUIRE(Shows(player, start, kRed));
    // A hundred times through and one picture on.
    CHECK(Settles(player, start + 60s + 210ms));
    // And no further, however often it is asked.
    CHECK_FALSE(player.Update(start + 60s + 220ms));
    CHECK(PixelAt(*player.Picture(), 0, 0) == kGreen);
}

TEST_CASE("Player: a movie that is held plays once and stays on its last picture")
{
    Movie::MoviePlayer player{ThreeColors(), Movie::MovieSound::Play, Movie::MovieEnd::Hold};
    const Clock::time_point start = Clock::now();
    REQUIRE(Shows(player, start, kRed));
    CHECK(Shows(player, start + 210ms, kGreen));
    CHECK(Shows(player, start + 410ms, kBlue));
    std::this_thread::sleep_for(20ms);
    CHECK_FALSE(player.Update(start + 610ms));
    CHECK_FALSE(player.Update(start + 1h));
    CHECK(PixelAt(*player.Picture(), 0, 0) == kBlue);
    CHECK(player.PositionAt(start + 2s) == doctest::Approx(2.0));
}

TEST_CASE("Player: a held movie asked for only after its end shows its last picture")
{
    Movie::MoviePlayer player{ThreeColors(), Movie::MovieSound::Play, Movie::MovieEnd::Hold};
    const Clock::time_point start = Clock::now();
    REQUIRE(Shows(player, start, kRed));
    CHECK(Shows(player, start + 60s, kBlue));
}

TEST_CASE("Player: a single picture stays up")
{
    Movie::MoviePlayer player{Shared(ReadFixture("still.webp")), Movie::MovieSound::Play};
    const Clock::time_point start = Clock::now();
    REQUIRE(Shows(player, start, kRed));
    std::this_thread::sleep_for(20ms);
    CHECK_FALSE(player.Update(start + 1h));
    CHECK(player.Picture() != nullptr);
}

TEST_CASE("Player: its sound is there with its first picture, when it is asked for")
{
    const std::shared_ptr<const Movie::MovieFile> movie = Shared(ReadFixture("tone.mpg"));
    for (const Movie::MovieSound wanted : {Movie::MovieSound::Play, Movie::MovieSound::Leave})
    {
        Movie::MoviePlayer player{movie, wanted};
        CHECK(player.Sound() == nullptr);
        const Clock::time_point giveUp = Clock::now() + kPatience;
        while (!player.Update(Clock::now()) && Clock::now() < giveUp)
        {
            std::this_thread::sleep_for(1ms);
        }
        REQUIRE(player.Picture() != nullptr);
        CHECK((player.Sound() != nullptr) == (wanted == Movie::MovieSound::Play));
    }
}

TEST_CASE("Player: it can go away at any moment")
{
    const std::shared_ptr<const Movie::MovieFile> movie = Shared(ReadFixture("tone.mpg"));
    constexpr int32_t kTimes = 50;
    for (int32_t i = 0; i < kTimes; ++i)
    {
        Movie::MoviePlayer player{movie, Movie::MovieSound::Play};
        (void)player.Update(Clock::now());
    }
}
