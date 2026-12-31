/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestMovieKind.cpp
/// @brief Movies are an asset kind: new files are given it, the cook refuses one
/// that would not play and ships the rest as authored, one loads by id, and the
/// asset store loads one as its sound.

#include "MovieTesting.hpp"

#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Core/AssetProvider.hpp>
#include <Assisi/Movie/Movie.hpp>
#include <Assisi/Movie/MovieReader.hpp>

#include <doctest/doctest.h>

#include <cstddef>
#include <expected>
#include <memory>
#include <span>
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

/// @p source cooked, as the game reads it back.
Movie::MovieFile CookAndRead(const std::vector<std::byte> &source)
{
    const std::expected<std::vector<std::byte>, Core::AssetError> cooked =
        Core::AssetKindRegistry::Instance().CookStepFor(Movie::kMovieKind)->cook(source, Core::NoCookContext());
    REQUIRE(cooked.has_value());
    std::expected<Movie::MovieFile, Core::AssetError> movie = Movie::ReadCookedMovie(*cooked);
    REQUIRE(movie.has_value());
    return std::move(*movie);
}

/// What the kind's load is given for @p fixture.
std::vector<std::byte> Payload(std::string_view fixture)
{
    const std::expected<Movie::MovieFile, Core::AssetError> movie = Movie::ReadMovie(ReadFixture(fixture));
    REQUIRE(movie.has_value());
    return Movie::WriteMovie(*movie);
}

const Core::AssetId kAnyId = Core::DerivedAssetId("ui/clouds.mpg");

} // namespace

TEST_CASE("A new .gif, .webp, .mpg or .amov file is given the movie kind")
{
    for (const std::string_view extension : {".gif", ".webp", ".mpg", ".amov"})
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
        const Movie::MovieFile movie = CookAndRead(source);
        CHECK(movie.bytes == source);
        CHECK(movie.sound.empty());
        CHECK(movie.hasSound == (fixture == "tone.mpg"));
    }
    const std::expected<std::vector<std::byte>, Core::AssetError> refused =
        step->cook(ReadFixture("mpeg2.mpg"), Core::NoCookContext());
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == Core::AssetErrorCode::UnsupportedEncoding);
}

TEST_CASE("A cooked movie that is cut short is refused")
{
    const std::vector<std::byte> whole = Payload("colors.webp");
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
    const std::expected<std::shared_ptr<void>, Core::AssetError> sound = kind->load(Payload("tone.mpg"));
    REQUIRE(sound.has_value());
    const std::expected<Movie::MovieFile, Core::AssetError> movie = Movie::ReadMovie(tone);
    CHECK(std::static_pointer_cast<const Audio::PcmClip>(*sound)->samples == Movie::DecodeSound(*movie)->samples);

    CHECK(kind->load(Payload("silent.mpg")).error() == Core::AssetErrorCode::WrongType);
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
