/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestGif.cpp
/// @brief A GIF's pictures are put together as a browser puts them together:
/// drawn over each other, cleared or put back as each asks, and timed alike.

#include "MovieTesting.hpp"

#include <Assisi/Movie/MovieReader.hpp>

#include <doctest/doctest.h>

#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <vector>

using namespace Assisi;
using namespace Assisi::Movie::Testing;

namespace
{

constexpr std::uint8_t kSide = 4;
constexpr std::uint8_t kHalf = 2;
/// A fifth of a second, in hundredths.
constexpr std::uint8_t kDelay = 20;
constexpr double kDelaySeconds = 0.2;

GifPicture Whole(GifColor color, GifDisposal disposal)
{
    return GifPicture{.color = color, .disposal = disposal, .width = kSide, .height = kSide, .delay = kDelay};
}

/// The top left quarter.
GifPicture Quarter(GifColor color, GifDisposal disposal)
{
    return GifPicture{.color = color, .disposal = disposal, .width = kHalf, .height = kHalf, .delay = kDelay};
}

Movie::MovieFile Read(const std::vector<GifPicture> &pictures)
{
    std::expected<Movie::MovieFile, Core::AssetError> movie = Movie::ReadMovie(BuildGif(kSide, kSide, pictures));
    REQUIRE(movie.has_value());
    return std::move(*movie);
}

/// Every picture of @p movie, once through.
std::vector<Image::DecodedImage> AllPictures(const Movie::MovieFile &movie)
{
    const std::unique_ptr<Movie::MovieReader> reader = Movie::OpenMovie(movie);
    REQUIRE(reader != nullptr);
    std::vector<Image::DecodedImage> pictures;
    while (reader->Next())
    {
        reader->CopyTo(pictures.emplace_back());
    }
    return pictures;
}

} // namespace

TEST_CASE("GIF: a picture is drawn over the one before it")
{
    const std::vector<Image::DecodedImage> pictures =
        AllPictures(Read({Whole(GifColor::Red, GifDisposal::Keep), Quarter(GifColor::Green, GifDisposal::Keep)}));
    REQUIRE(pictures.size() == 2);
    CHECK(PixelAt(pictures[0], 0, 0) == kRed);
    CHECK(PixelAt(pictures[1], 0, 0) == kGreen);
    CHECK(PixelAt(pictures[1], 3, 3) == kRed);
}

TEST_CASE("GIF: what the first picture leaves uncovered is see-through")
{
    const std::vector<Image::DecodedImage> pictures = AllPictures(Read({Quarter(GifColor::Green, GifDisposal::Keep)}));
    REQUIRE(pictures.size() == 1);
    CHECK(PixelAt(pictures[0], 0, 0) == kGreen);
    CHECK(PixelAt(pictures[0], 3, 3)[3] == 0);
}

TEST_CASE("GIF: a picture that asks to be cleared leaves its place see-through")
{
    const std::vector<Image::DecodedImage> pictures =
        AllPictures(Read({Whole(GifColor::Red, GifDisposal::Keep), Quarter(GifColor::Green, GifDisposal::Clear),
                          Quarter(GifColor::SeeThrough, GifDisposal::Keep)}));
    REQUIRE(pictures.size() == 3);
    CHECK(PixelAt(pictures[1], 0, 0) == kGreen);
    CHECK(PixelAt(pictures[2], 0, 0)[3] == 0);
    CHECK(PixelAt(pictures[2], 3, 3) == kRed);
}

TEST_CASE("GIF: a picture that asks for it is taken away to show what was there before")
{
    const std::vector<Image::DecodedImage> pictures = AllPictures(
        Read({Whole(GifColor::Red, GifDisposal::Keep), Quarter(GifColor::Green, GifDisposal::PutBack),
              Quarter(GifColor::SeeThrough, GifDisposal::PutBack), Quarter(GifColor::SeeThrough, GifDisposal::Keep)}));
    REQUIRE(pictures.size() == 4);
    CHECK(PixelAt(pictures[1], 0, 0) == kGreen);
    CHECK(PixelAt(pictures[2], 0, 0) == kRed);
    CHECK(PixelAt(pictures[3], 0, 0) == kRed);
}

TEST_CASE("GIF: one with no see-through colour still leaves what it does not cover see-through")
{
    GifPicture first = Quarter(GifColor::Green, GifDisposal::Clear);
    first.hasSeeThrough = false;
    GifPicture second = Quarter(GifColor::Red, GifDisposal::Keep);
    second.hasSeeThrough = false;
    second.x = kHalf;
    const std::vector<Image::DecodedImage> pictures = AllPictures(Read({first, second}));
    REQUIRE(pictures.size() == 2);
    CHECK(PixelAt(pictures[0], 0, 0) == kGreen);
    CHECK(PixelAt(pictures[0], 3, 3)[3] == 0);
    CHECK(PixelAt(pictures[1], 0, 0)[3] == 0);
    CHECK(PixelAt(pictures[1], 2, 0) == kRed);
}

TEST_CASE("GIF: a picture is put back to what was left once the one before it was cleared")
{
    const std::vector<Image::DecodedImage> pictures =
        AllPictures(Read({Whole(GifColor::Red, GifDisposal::Clear), Quarter(GifColor::Green, GifDisposal::PutBack),
                          Quarter(GifColor::SeeThrough, GifDisposal::Keep)}));
    REQUIRE(pictures.size() == 3);
    CHECK(PixelAt(pictures[1], 0, 0) == kGreen);
    CHECK(PixelAt(pictures[1], 3, 3)[3] == 0);
    CHECK(PixelAt(pictures[2], 0, 0)[3] == 0);
}

TEST_CASE("GIF: a first picture that asks to be put back leaves nothing")
{
    const std::vector<Image::DecodedImage> pictures = AllPictures(
        Read({Whole(GifColor::Red, GifDisposal::PutBack), Quarter(GifColor::SeeThrough, GifDisposal::Keep)}));
    REQUIRE(pictures.size() == 2);
    CHECK(PixelAt(pictures[0], 3, 3) == kRed);
    CHECK(PixelAt(pictures[1], 3, 3)[3] == 0);
}

TEST_CASE("GIF: started over, it gives the same pictures at the same times")
{
    const Movie::MovieFile movie =
        Read({Quarter(GifColor::Green, GifDisposal::Keep), Whole(GifColor::Blue, GifDisposal::Keep)});
    CHECK(movie.seconds == doctest::Approx(2 * kDelaySeconds));

    const std::unique_ptr<Movie::MovieReader> reader = Movie::OpenMovie(movie);
    REQUIRE(reader != nullptr);
    for (int32_t round = 0; round < 2; ++round)
    {
        CAPTURE(round);
        Image::DecodedImage picture;
        CHECK(reader->Next() == std::optional<double>{0.0});
        reader->CopyTo(picture);
        CHECK(PixelAt(picture, 0, 0) == kGreen);
        CHECK(PixelAt(picture, 3, 3)[3] == 0);
        CHECK(reader->Next().value_or(0.0) == doctest::Approx(kDelaySeconds));
        CHECK_FALSE(reader->Next().has_value());
        reader->Rewind();
    }
}

TEST_CASE("GIF: a picture shown for no time is shown for a tenth of a second")
{
    GifPicture first = Whole(GifColor::Red, GifDisposal::Keep);
    first.delay = 0;
    GifPicture second = Whole(GifColor::Blue, GifDisposal::Keep);
    second.delay = 2;
    CHECK(Read({first, second}).seconds == doctest::Approx(0.12));
}

TEST_CASE("GIF: a single picture has no length")
{
    CHECK(Read({Whole(GifColor::Red, GifDisposal::Keep)}).seconds == 0.0);
}

TEST_CASE("GIF: one cut short anywhere is refused")
{
    const std::vector<std::byte> whole =
        BuildGif(kSide, kSide, {Whole(GifColor::Red, GifDisposal::Keep), Quarter(GifColor::Green, GifDisposal::Keep)});
    REQUIRE(Movie::ReadMovie(whole).has_value());
    for (std::size_t length = 0; length < whole.size(); ++length)
    {
        CAPTURE(length);
        CHECK_FALSE(Movie::ReadMovie(std::span{whole}.first(length)).has_value());
    }
}
