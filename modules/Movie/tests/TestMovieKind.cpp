/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestMovieKind.cpp
/// @brief Movies are an asset kind: new files are given it, the cook refuses one
/// that would not play and ships the rest as authored, with the sound file beside
/// a GIF or WebP, one loads by id, and the asset store loads one as its sound.

#include "MovieTesting.hpp"

#include <Assisi/Audio/AudioFormat.hpp>
#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Core/AssetProvider.hpp>
#include <Assisi/Movie/Movie.hpp>
#include <Assisi/Movie/MovieReader.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <typeindex>
#include <vector>

using namespace Assisi;
using namespace Assisi::Movie::Testing;

namespace
{

/// One cooked blob, whatever id is asked for.
class OneBlob final : public Core::AssetProvider
{
  public:
    explicit OneBlob(std::vector<std::byte> blob) : _blob(std::move(blob)) {}

    [[nodiscard]] std::expected<std::vector<std::byte>, Core::AssetError> Open(Core::AssetId) const override
    {
        return _blob;
    }

    [[nodiscard]] std::expected<Core::AssetId, Core::AssetError> Resolve(std::string_view) const override
    {
        return std::unexpected(Core::AssetErrorCode::UnknownAssetId);
    }

  private:
    std::vector<std::byte> _blob;
};

/// A movie being cooked, and the files around it.
class FilesAround final : public Core::AssetCookContext
{
  public:
    using Files = std::map<std::string, std::vector<std::byte>, std::less<>>;

    FilesAround(std::string path, Files files) : _path(std::move(path)), _files(std::move(files)) {}

    [[nodiscard]] std::string_view Path() const override { return _path; }

    [[nodiscard]] std::expected<std::vector<std::byte>, std::string> Read(std::string_view vpath) const override
    {
        const Files::const_iterator found = _files.find(vpath);
        if (found == _files.end())
        {
            return std::unexpected(std::string{"no such file"});
        }
        return found->second;
    }

    [[nodiscard]] std::optional<Core::AssetId> IdFor(std::string_view) const override { return std::nullopt; }
    [[nodiscard]] std::optional<std::string> KindNameOf(Core::AssetId) const override { return std::nullopt; }
    void Report(std::string message) const override { _reported += message; }

    [[nodiscard]] const std::string &Reported() const { return _reported; }

  private:
    std::string _path;
    Files _files;
    mutable std::string _reported;
};

/// @p source cooked with @p context, as the game reads it back.
Movie::MovieFile CookAndRead(const std::vector<std::byte> &source, const Core::AssetCookContext &context)
{
    const std::expected<std::vector<std::byte>, Core::AssetError> cooked =
        Core::AssetKindRegistry::Instance().CookStepFor(Movie::kMovieKind)->cook(source, context);
    REQUIRE(cooked.has_value());
    std::expected<Movie::MovieFile, Core::AssetError> movie = Movie::ReadCookedMovie(*cooked);
    REQUIRE(movie.has_value());
    return std::move(*movie);
}

/// Two pictures, half a second each: longer than the sound fixtures.
std::vector<std::byte> SecondLongGif()
{
    constexpr std::uint8_t kSide = 2;
    constexpr std::uint8_t kDelay = 50;
    const GifPicture red{.width = kSide, .height = kSide, .delay = kDelay};
    const GifPicture blue{.color = GifColor::Blue, .width = kSide, .height = kSide, .delay = kDelay};
    return BuildGif(kSide, kSide, {red, blue});
}

const Core::AssetId kAnyId = Core::DerivedAssetId("ui/clouds.mpg");

} // namespace

TEST_CASE("A new .gif, .webp or .mpg file is given the movie kind")
{
    for (const std::string_view extension : {".gif", ".webp", ".mpg"})
    {
        CAPTURE(extension);
        const Core::AssetKind *kind = Core::AssetKindRegistry::Instance().KindForNewFile(extension);
        REQUIRE(kind != nullptr);
        CHECK(kind->id == Movie::kMovieKind);
    }
}

TEST_CASE("The movie cook step ships a movie as authored and refuses one that would not play")
{
    const Core::AssetCookStep *step = Core::AssetKindRegistry::Instance().CookStepFor(Movie::kMovieKind);
    REQUIRE(step != nullptr);
    for (const std::string_view fixture : {"colors.webp", "still.webp", "silent.mpg", "tone.mpg"})
    {
        CAPTURE(fixture);
        const std::vector<std::byte> source = ReadFixture(fixture);
        const Movie::MovieFile movie = CookAndRead(source, Core::NoCookContext());
        CHECK(movie.bytes == source);
        CHECK(movie.sound.empty());
        CHECK(movie.hasSound == (fixture == "tone.mpg"));
    }
    const std::expected<std::vector<std::byte>, Core::AssetError> refused =
        step->cook(ReadFixture("mpeg2.mpg"), Core::NoCookContext());
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == Core::AssetErrorCode::UnsupportedEncoding);
}

TEST_CASE("A GIF or WebP is cooked with the sound file of its name, which plays for as long as its pictures")
{
    const std::vector<std::byte> ogg = ReadSoundFixture("tone.ogg");
    const std::vector<std::byte> flac = ReadSoundFixture("tone.flac");
    REQUIRE_FALSE(ogg.empty());
    REQUIRE_FALSE(flac.empty());

    const Movie::MovieFile gif = CookAndRead(SecondLongGif(), FilesAround{"ui/face.gif", {{"ui/face.flac", flac}}});
    CHECK(gif.sound == flac);
    REQUIRE(gif.hasSound);
    const std::vector<float> samples = Movie::DecodeSound(gif)->samples;
    const std::vector<float> tone = Audio::DecodeClip(flac)->samples;
    REQUIRE(samples.size() == static_cast<std::size_t>(Audio::kSampleRate) * Audio::kChannelCount);
    REQUIRE(tone.size() < samples.size());
    CHECK(std::equal(tone.begin(), tone.end(), samples.begin()));
    CHECK(std::all_of(samples.begin() + std::ssize(tone), samples.end(), [](float sample) { return sample == 0.f; }));

    // The first of the formats that is there.
    const FilesAround both{"ui/face.webp", {{"ui/face.wav", flac}, {"ui/face.ogg", ogg}, {"ui/other.ogg", flac}}};
    CHECK(CookAndRead(ReadFixture("colors.webp"), both).sound == ogg);
    const FilesAround other{"ui/face.webp", {{"ui/other.ogg", ogg}}};
    CHECK_FALSE(CookAndRead(ReadFixture("colors.webp"), other).hasSound);
}

TEST_CASE("A video, and a single picture, take no sound file")
{
    const std::vector<std::byte> ogg = ReadSoundFixture("tone.ogg");
    CHECK(CookAndRead(ReadFixture("silent.mpg"), FilesAround{"face.mpg", {{"face.ogg", ogg}}}).sound.empty());
    CHECK(CookAndRead(ReadFixture("still.webp"), FilesAround{"face.webp", {{"face.ogg", ogg}}}).sound.empty());
}

TEST_CASE("A movie whose sound file does not decode fails the cook, which names the file")
{
    const Core::AssetCookStep *step = Core::AssetKindRegistry::Instance().CookStepFor(Movie::kMovieKind);
    REQUIRE(step != nullptr);
    const FilesAround context{"ui/face.webp", {{"ui/face.ogg", ReadFixture("colors.webp")}}};
    CHECK_FALSE(step->cook(ReadFixture("colors.webp"), context).has_value());
    CHECK(context.Reported().find("ui/face.ogg") != std::string::npos);
}

TEST_CASE("A movie is cooked again when any sound file it could have changes")
{
    const Core::AssetCookStep *step = Core::AssetKindRegistry::Instance().CookStepFor(Movie::kMovieKind);
    REQUIRE(step != nullptr);
    REQUIRE(step->dependencies);
    CHECK(step->dependencies(ReadFixture("colors.webp"), FilesAround{"ui.v2/face.webp", {}}) ==
          std::vector<std::string>{"ui.v2/face.ogg", "ui.v2/face.flac", "ui.v2/face.wav"});
}

TEST_CASE("A cooked movie that is cut short is refused")
{
    const std::vector<std::byte> whole = Movie::WriteMovie(ReadFixture("colors.webp"), {});
    CHECK(Movie::ReadCookedMovie(whole).has_value());
    CHECK_FALSE(Movie::ReadCookedMovie(std::span{whole}.first(whole.size() - 1)).has_value());
    CHECK_FALSE(Movie::ReadCookedMovie(std::span{whole}.first(4)).has_value());
}

TEST_CASE("The movie kind loads a movie as its sound, and refuses one that has none")
{
    const Core::AssetKind *kind = Core::AssetKindRegistry::Instance().Find(Movie::kMovieKind);
    REQUIRE(kind != nullptr);
    REQUIRE(kind->valueType == std::type_index(typeid(Audio::PcmClip)));
    const std::vector<std::byte> tone = ReadFixture("tone.mpg");
    const std::expected<std::shared_ptr<void>, Core::AssetError> sound = kind->load(Movie::WriteMovie(tone, {}));
    REQUIRE(sound.has_value());
    const std::expected<Movie::MovieFile, Core::AssetError> movie = Movie::ReadMovie(tone);
    CHECK(std::static_pointer_cast<const Audio::PcmClip>(*sound)->samples == Movie::DecodeSound(*movie)->samples);

    CHECK(kind->load(Movie::WriteMovie(ReadFixture("silent.mpg"), {})).error() == Core::AssetErrorCode::WrongType);
}

TEST_CASE("A cooked movie loads by id, and an asset of another kind does not")
{
    const Core::AssetKind *kind = Core::AssetKindRegistry::Instance().Find(Movie::kMovieKind);
    REQUIRE(kind != nullptr);
    std::expected<std::vector<std::byte>, Core::AssetError> blob =
        Core::CookAssetBytes(*kind, ReadFixture("silent.mpg"));
    REQUIRE(blob.has_value());
    const std::expected<std::shared_ptr<const Movie::MovieFile>, Core::AssetError> movie =
        Movie::LoadMovie(OneBlob{*blob}, kAnyId);
    REQUIRE(movie.has_value());
    CHECK((*movie)->bytes == ReadFixture("silent.mpg"));

    Core::BitWriter writer;
    Core::WriteCookedHeader(writer, Core::kTextureKind);
    const std::expected<std::shared_ptr<const Movie::MovieFile>, Core::AssetError> texture =
        Movie::LoadMovie(OneBlob{{writer.Data().begin(), writer.Data().end()}}, kAnyId);
    REQUIRE_FALSE(texture.has_value());
    CHECK(texture.error() == Core::AssetErrorCode::WrongType);
}
