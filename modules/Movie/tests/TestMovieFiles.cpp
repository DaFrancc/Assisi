/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestMovieFiles.cpp
/// @brief WebP and MPEG-1 files as real encoders write them: their size, length,
/// pictures and sound, and which files are refused.

#include "MovieTesting.hpp"

#include <Assisi/Audio/AudioFormat.hpp>
#include <Assisi/Movie/MovieReader.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

using namespace Assisi;
using namespace Assisi::Movie::Testing;

namespace
{

/// The video fixtures: ten pictures at 25 a second, in five colours twice over.
constexpr std::size_t kVideoPictures = 10;
constexpr double kPictureSeconds = 1.0 / 25.0;
constexpr double kVideoSeconds = 0.4;

Movie::MovieFile Read(std::string_view fixture)
{
    std::expected<Movie::MovieFile, Core::AssetError> movie = Movie::ReadMovie(ReadFixture(fixture));
    REQUIRE(movie.has_value());
    return std::move(*movie);
}

float Loudest(std::span<const float> samples)
{
    float loudest = 0.f;
    for (const float sample : samples)
    {
        loudest = std::max(loudest, std::abs(sample));
    }
    return loudest;
}

} // namespace

TEST_CASE("WebP: its pictures keep how see-through they are, each for its own time")
{
    const Movie::MovieFile movie = Read("colors.webp");
    CHECK(movie.format == Movie::MovieFormat::WebP);
    CHECK(movie.width == 6);
    CHECK(movie.height == 4);
    CHECK(movie.seconds == doctest::Approx(0.35));
    CHECK_FALSE(movie.hasSound);

    const std::unique_ptr<Movie::MovieReader> reader = Movie::OpenMovie(movie);
    REQUIRE(reader != nullptr);
    Image::DecodedImage picture;
    for (int32_t round = 0; round < 2; ++round)
    {
        CAPTURE(round);
        CHECK(reader->Next() == std::optional<double>{0.0});
        reader->CopyTo(picture);
        CHECK(PixelAt(picture, 5, 3) == kRed);
        CHECK(reader->Next().value_or(0.0) == doctest::Approx(0.05));
        reader->CopyTo(picture);
        CHECK(PixelAt(picture, 5, 3) == Rgba{0, 255, 0, 128});
        CHECK(reader->Next().value_or(0.0) == doctest::Approx(0.15));
        reader->CopyTo(picture);
        CHECK(PixelAt(picture, 5, 3)[3] == 0);
        CHECK_FALSE(reader->Next().has_value());
        reader->Rewind();
    }
}

TEST_CASE("WebP: a still one is a single picture without a length")
{
    const Movie::MovieFile movie = Read("still.webp");
    CHECK(movie.seconds == 0.0);
    const std::unique_ptr<Movie::MovieReader> reader = Movie::OpenMovie(movie);
    REQUIRE(reader != nullptr);
    CHECK(reader->Next().has_value());
    CHECK_FALSE(reader->Next().has_value());
}

TEST_CASE("Video: every picture comes in order, opaque and at its time")
{
    const Rgba white{255, 255, 255, 255};
    const Rgba black{0, 0, 0, 255};
    const std::vector<Rgba> colors{kRed, kGreen, kBlue, white, black};
    for (const std::string_view fixture : {"silent.mpg", "tone.mpg"})
    {
        CAPTURE(fixture);
        const Movie::MovieFile movie = Read(fixture);
        CHECK(movie.format == Movie::MovieFormat::Mpeg);
        CHECK(movie.width == 48);
        CHECK(movie.height == 32);
        CHECK(movie.seconds == doctest::Approx(kVideoSeconds));

        const std::unique_ptr<Movie::MovieReader> reader = Movie::OpenMovie(movie);
        REQUIRE(reader != nullptr);
        Image::DecodedImage picture;
        for (std::size_t index = 0; index < 2 * kVideoPictures; ++index)
        {
            CAPTURE(index);
            if (index == kVideoPictures)
            {
                CHECK_FALSE(reader->Next().has_value());
                reader->Rewind();
            }
            const std::optional<double> at = reader->Next();
            REQUIRE(at.has_value());
            CHECK(*at == doctest::Approx(static_cast<double>(index % kVideoPictures) * kPictureSeconds));
            reader->CopyTo(picture);
            CHECK(IsNear(PixelAt(picture, 24, 16), colors[index % colors.size()]));
        }
    }
}

TEST_CASE("Video: its sound is exactly as long as its pictures")
{
    const Movie::MovieFile silent = Read("silent.mpg");
    CHECK_FALSE(silent.hasSound);
    CHECK_FALSE(Movie::DecodeSound(silent).has_value());

    const Movie::MovieFile movie = Read("tone.mpg");
    REQUIRE(movie.hasSound);
    const std::optional<Audio::PcmClip> sound = Movie::DecodeSound(movie);
    REQUIRE(sound.has_value());
    CHECK(sound->Frames() == static_cast<std::size_t>(kVideoSeconds * Audio::kSampleRate));
    // A sine of an eighth of full loudness, which is what the encoder was given.
    CHECK(Loudest(sound->samples) == doctest::Approx(0.125).epsilon(0.1));
}

TEST_CASE("Video: sound that starts late or early is moved to where it belongs")
{
    // How long the fixture's encoder is silent for before the tone.
    Movie::MovieFile movie = Read("tone.mpg");
    const std::vector<float> inPlace = Movie::DecodeSound(movie)->samples;

    constexpr double kShift = 0.1;
    const std::ptrdiff_t shifted =
        std::llround(kShift * Audio::kSampleRate) * static_cast<std::ptrdiff_t>(Audio::kChannelCount);
    movie.soundTiming.start += kShift;
    const std::vector<float> late = Movie::DecodeSound(movie)->samples;
    CHECK(late.size() == inPlace.size());
    CHECK(Loudest(std::span{late}.first(static_cast<std::size_t>(shifted) / 2)) == 0.f);
    CHECK(std::equal(late.begin() + shifted, late.end(), inPlace.begin()));

    movie.soundTiming.start -= 2 * kShift;
    const std::vector<float> early = Movie::DecodeSound(movie)->samples;
    CHECK(early.size() == inPlace.size());
    CHECK(std::equal(inPlace.begin() + shifted, inPlace.end(), early.begin()));
}

TEST_CASE("Files that are no movie, or one this build cannot decode, are refused by name")
{
    const std::expected<Movie::MovieFile, Core::AssetError> mpeg2 = Movie::ReadMovie(ReadFixture("mpeg2.mpg"));
    REQUIRE_FALSE(mpeg2.has_value());
    CHECK(mpeg2.error() == Core::AssetErrorCode::UnsupportedEncoding);
    CHECK(mpeg2.error().detail.find("MPEG-2") != std::string::npos);

    const std::vector<std::byte> webP = ReadFixture("colors.webp");
    const std::expected<Movie::MovieFile, Core::AssetError> cut =
        Movie::ReadMovie(std::span{webP}.first(webP.size() / 2));
    REQUIRE_FALSE(cut.has_value());
    CHECK(cut.error() == Core::AssetErrorCode::CorruptAsset);

    // The start of a video and nothing after it.
    const std::vector<std::byte> video = ReadFixture("silent.mpg");
    CHECK_FALSE(Movie::ReadMovie(std::span{video}.first(20)).has_value());

    const std::string text = "not a movie at all";
    CHECK_FALSE(Movie::ReadMovie(std::as_bytes(std::span{text})).has_value());
    CHECK_FALSE(Movie::ReadMovie({}).has_value());
}
