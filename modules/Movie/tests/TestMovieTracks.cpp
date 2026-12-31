/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestMovieTracks.cpp
/// @brief A `.amov` joins a video and a sound file: how long the movie is, when
/// each picture and each sample plays, and which files are refused.

#include "MovieTesting.hpp"

#include <Assisi/Audio/AudioFormat.hpp>
#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Movie/Movie.hpp>
#include <Assisi/Movie/MovieReader.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace Assisi;
using namespace Assisi::Movie::Testing;

namespace
{

/// The files a `.amov` can name, and what its cook reports.
class ProjectFiles final : public Core::AssetCookContext
{
  public:
    explicit ProjectFiles(std::string path) : _path(std::move(path)) {}

    void Add(const std::string &path, std::vector<std::byte> bytes) { _files[path] = std::move(bytes); }

    [[nodiscard]] std::string_view Path() const override { return _path; }

    [[nodiscard]] std::expected<std::vector<std::byte>, std::string> Read(std::string_view vpath) const override
    {
        const std::map<std::string, std::vector<std::byte>, std::less<>>::const_iterator found = _files.find(vpath);
        if (found == _files.end())
        {
            return std::unexpected("\"" + std::string{vpath} + "\" is not there");
        }
        return found->second;
    }

    [[nodiscard]] std::optional<Core::AssetId> IdFor(std::string_view) const override { return std::nullopt; }
    [[nodiscard]] std::optional<std::string> KindNameOf(Core::AssetId) const override { return std::nullopt; }
    void Report(std::string message) const override { _reported += message; }

    [[nodiscard]] const std::string &Reported() const { return _reported; }

  private:
    std::string _path;
    std::map<std::string, std::vector<std::byte>, std::less<>> _files;
    mutable std::string _reported;
};

/// Red, then blue, for @p delay hundredths of a second each.
std::vector<std::byte> TwoColors(std::uint8_t delay)
{
    constexpr std::uint8_t kSide = 2;
    const GifPicture red{.width = kSide, .height = kSide, .delay = delay};
    const GifPicture blue{.color = GifColor::Blue, .width = kSide, .height = kSide, .delay = delay};
    return BuildGif(kSide, kSide, {red, blue});
}

/// second.gif lasts a second and blink.gif a tenth. The tone lasts a quarter.
ProjectFiles Project(std::string path = "ui/face.amov")
{
    constexpr std::uint8_t kHalfSecond = 50;
    constexpr std::uint8_t kTwentieth = 5;
    ProjectFiles files{std::move(path)};
    files.Add("ui/second.gif", TwoColors(kHalfSecond));
    files.Add("ui/blink.gif", TwoColors(kTwentieth));
    files.Add("ui/still.webp", ReadFixture("still.webp"));
    files.Add("ui/tone.mpg", ReadFixture("tone.mpg"));
    files.Add("audio/tone.flac", ReadSoundFixture("tone.flac"));
    return files;
}

std::vector<std::byte> BytesOf(std::string_view text)
{
    const std::span<const std::byte> bytes = std::as_bytes(std::span{text});
    return {bytes.begin(), bytes.end()};
}

/// A `.amov` whose fields are @p fields.
std::vector<std::byte> Tracks(std::string_view fields)
{
    return BytesOf(R"({"version": 1, "type": "MovieTracks", )" + std::string{fields} + "}");
}

const Core::AssetCookStep &CookStep()
{
    const Core::AssetCookStep *const step = Core::AssetKindRegistry::Instance().CookStepFor(Movie::kMovieKind);
    REQUIRE(step != nullptr);
    return *step;
}

/// The movie a `.amov` of @p video, the tone and @p fields is in the game.
Movie::MovieFile Join(std::string_view video, std::string_view fields = {})
{
    std::string text = R"("video": "ui/)" + std::string{video} + R"(", "audio": "audio/tone.flac")";
    if (!fields.empty())
    {
        text.append(", ").append(fields);
    }
    const ProjectFiles files = Project();
    const std::expected<std::vector<std::byte>, Core::AssetError> cooked = CookStep().cook(Tracks(text), files);
    CAPTURE(files.Reported());
    REQUIRE(cooked.has_value());
    std::expected<Movie::MovieFile, Core::AssetError> movie = Movie::ReadCookedMovie(*cooked);
    REQUIRE(movie.has_value());
    return std::move(*movie);
}

/// Checks that @p movie shows red and blue in turn at @p times, and nothing after.
void CheckPictures(const Movie::MovieFile &movie, const std::vector<double> &times)
{
    const std::unique_ptr<Movie::MovieReader> reader = Movie::OpenMovie(movie);
    REQUIRE(reader != nullptr);
    Image::DecodedImage picture;
    // Twice, since a movie plays over and over.
    for (int32_t round = 0; round < 2; ++round)
    {
        for (std::size_t i = 0; i < times.size(); ++i)
        {
            CAPTURE(i);
            const std::optional<double> at = reader->Next();
            REQUIRE(at.has_value());
            CHECK(*at == doctest::Approx(times[i]));
            reader->CopyTo(picture);
            CHECK(PixelAt(picture, 0, 0) == (i % 2 == 0 ? kRed : kBlue));
        }
        CHECK_FALSE(reader->Next().has_value());
        reader->Rewind();
    }
}

const std::vector<float> &Tone()
{
    static const std::vector<float> samples = Audio::DecodeClip(ReadSoundFixture("tone.flac"))->samples;
    return samples;
}

double ToneSeconds()
{
    return static_cast<double>(Tone().size()) / (static_cast<double>(Audio::kSampleRate) * Audio::kChannelCount);
}

std::ptrdiff_t SamplesIn(double seconds)
{
    return static_cast<std::ptrdiff_t>(seconds * Audio::kSampleRate) *
           static_cast<std::ptrdiff_t>(Audio::kChannelCount);
}

bool IsSilent(std::span<const float> samples)
{
    return std::ranges::all_of(samples, [](float sample) { return sample == 0.f; });
}

/// How often the left ear's samples change sign, which a slower sound does as
/// often as the same one played faster.
std::ptrdiff_t Crossings(std::span<const float> samples)
{
    std::ptrdiff_t count = 0;
    for (std::size_t i = Audio::kChannelCount; i < samples.size(); i += Audio::kChannelCount)
    {
        count += (samples[i] < 0.f) != (samples[i - Audio::kChannelCount] < 0.f) ? 1 : 0;
    }
    return count;
}

} // namespace

TEST_CASE("Tracks: with no settings a movie is as long as its video, and each track plays once")
{
    REQUIRE(ToneSeconds() < 1.0);
    const Movie::MovieFile movie = Join("second.gif");
    CHECK(movie.seconds == doctest::Approx(1.0));
    CheckPictures(movie, {0.0, 0.5});

    const std::vector<float> sound = Movie::DecodeSound(movie)->samples;
    REQUIRE(std::ssize(sound) == SamplesIn(1.0));
    CHECK(std::equal(Tone().begin(), Tone().end(), sound.begin()));
    CHECK(IsSilent(std::span{sound}.subspan(Tone().size())));
}

TEST_CASE("Tracks: a sound longer than the movie is cut off, and so is a video")
{
    const std::vector<float> sound = Movie::DecodeSound(Join("blink.gif"))->samples;
    REQUIRE(std::ssize(sound) == SamplesIn(0.1));
    CHECK(std::equal(sound.begin(), sound.end(), Tone().begin()));

    const Movie::MovieFile movie = Join("second.gif", R"("length": "Audio")");
    CHECK(movie.seconds == doctest::Approx(ToneSeconds()));
    CheckPictures(movie, {0.0});
    CHECK(Movie::DecodeSound(movie)->samples == Tone());
}

TEST_CASE("Tracks: a video loops until the sound ends, and a sound until the video does")
{
    std::vector<double> times;
    for (double at = 0.0; at < ToneSeconds(); at += 0.05)
    {
        times.push_back(at);
    }
    CheckPictures(Join("blink.gif", R"("length": "Audio", "videoFit": "Loop")"), times);

    const std::vector<float> sound = Movie::DecodeSound(Join("second.gif", R"("audioFit": "Loop")"))->samples;
    REQUIRE(std::ssize(sound) == SamplesIn(1.0));
    for (std::size_t i = 0; i < sound.size(); ++i)
    {
        if (sound[i] != Tone()[i % Tone().size()])
        {
            FAIL("sample ", i, " is not the tone's");
        }
    }
}

TEST_CASE("Tracks: either is stretched to end with the other")
{
    CheckPictures(Join("second.gif", R"("length": "Audio", "videoFit": "Stretch")"), {0.0, ToneSeconds() / 2.0});
    CheckPictures(Join("blink.gif", R"("length": "Audio", "videoFit": "Stretch")"), {0.0, ToneSeconds() / 2.0});

    const std::vector<float> sound = Movie::DecodeSound(Join("second.gif", R"("audioFit": "Stretch")"))->samples;
    REQUIRE(std::ssize(sound) == SamplesIn(1.0));
    constexpr double kNearTheEnd = 0.95;
    CHECK_FALSE(IsSilent(std::span{sound}.subspan(static_cast<std::size_t>(SamplesIn(kNearTheEnd)))));
    CHECK(static_cast<double>(Crossings(sound)) ==
          doctest::Approx(static_cast<double>(Crossings(Tone()))).epsilon(0.02));
}

TEST_CASE("Tracks: each starts when it is told to, and the first picture is up until then")
{
    const Movie::MovieFile movie = Join("second.gif", R"("length": "Longest", "videoStart": 0.5, "audioStart": 0.25)");
    CHECK(movie.seconds == doctest::Approx(1.5));
    CheckPictures(movie, {0.0, 1.0});
    const std::vector<float> sound = Movie::DecodeSound(movie)->samples;
    REQUIRE(std::ssize(sound) == SamplesIn(1.5));
    CHECK(IsSilent(std::span{sound}.first(static_cast<std::size_t>(SamplesIn(0.25)))));
    CHECK(std::equal(Tone().begin(), Tone().end(), sound.begin() + SamplesIn(0.25)));

    CHECK(Join("blink.gif", R"("length": "Longest", "audioStart": 1)").seconds == doctest::Approx(1.0 + ToneSeconds()));
    // What starts late and is stretched still ends with the movie.
    CheckPictures(
        Join("blink.gif", R"("length": "Longest", "audioStart": 1.25, "videoStart": 0.5, "videoFit": "Stretch")"),
        {0.0, 0.5 + (0.75 + ToneSeconds()) / 2.0});
}

TEST_CASE("Tracks: a single picture plays for as long as the sound")
{
    const Movie::MovieFile movie = Join("still.webp", R"("length": "Audio", "videoFit": "Loop")");
    CHECK(movie.seconds == doctest::Approx(ToneSeconds()));
    CheckPictures(movie, {0.0});
    CHECK(Movie::DecodeSound(movie)->samples == Tone());
}

TEST_CASE("Tracks: the sound file is heard and not the video's own")
{
    const std::vector<float> sound = Movie::DecodeSound(Join("tone.mpg"))->samples;
    REQUIRE(sound.size() > Tone().size());
    CHECK(std::equal(Tone().begin(), Tone().end(), sound.begin()));
}

TEST_CASE("Tracks: a file that makes no movie fails the cook, which says why")
{
    struct Refusal
    {
        std::string_view fields;
        std::string_view reason;
    };
    const std::vector<Refusal> refusals{
        {R"("video": "ui/second.gif")", "has to name both"},
        {R"("video": "ui/none.gif", "audio": "audio/tone.flac")", "ui/none.gif"},
        {R"("video": "ui/second.gif", "audio": "audio/none.ogg")", "audio/none.ogg"},
        {R"("video": "audio/tone.flac", "audio": "audio/tone.flac")", "its video \"audio/tone.flac\" does not play"},
        {R"("video": "ui/second.gif", "audio": "ui/still.webp")", "its audio \"ui/still.webp\" does not play"},
        {R"("video": "ui/second.gif", "audio": "audio/tone.flac", "audioStart": -1)", "zero seconds or more"},
        {R"("video": "ui/second.gif", "audio": "audio/tone.flac", "audioStart": 1)", "only after that"},
        {R"("video": "ui/still.webp", "audio": "audio/tone.flac")", "A single picture"},
        {R"("video": "ui/second.gif", "audio": "audio/tone.flac", "videoFit": "Bounce")", "a field"},
    };
    for (const Refusal &refusal : refusals)
    {
        CAPTURE(refusal.fields);
        const ProjectFiles files = Project();
        CHECK_FALSE(CookStep().cook(Tracks(refusal.fields), files).has_value());
        CAPTURE(files.Reported());
        CHECK(files.Reported().find(refusal.reason) != std::string::npos);
    }
    CHECK_FALSE(CookStep().cook(BytesOf("ui/second.gif"), Project()).has_value());
}

TEST_CASE("Tracks: a movie is cooked again when either file it names changes")
{
    REQUIRE(CookStep().dependencies);
    CHECK(CookStep().dependencies(Tracks(R"("video": "ui/a.webp", "audio": "audio/b.ogg")"), Project()) ==
          std::vector<std::string>{"ui/a.webp", "audio/b.ogg"});
    CHECK(CookStep().dependencies(ReadFixture("colors.webp"), Project("ui/a.webp")).empty());
}

TEST_CASE("Tracks: a sound file of the same name does not join a picture by itself")
{
    ProjectFiles files = Project("ui/face.webp");
    files.Add("ui/face.flac", ReadSoundFixture("tone.flac"));
    const std::expected<std::vector<std::byte>, Core::AssetError> cooked =
        CookStep().cook(ReadFixture("colors.webp"), files);
    REQUIRE(cooked.has_value());
    CHECK_FALSE(Movie::ReadCookedMovie(*cooked)->hasSound);
}
