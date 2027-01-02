/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestUiMovies.cpp
/// @brief A movie plays from when a draw list draws its texture until none does,
/// its sound with it, and gives its memory back in between.

#include <Assisi/App/UiMovies.hpp>
#include <Assisi/Audio/BusLayout.hpp>
#include <Assisi/Movie/Movie.hpp>
#include <Assisi/Movie/MovieReader.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace Assisi;
using namespace std::chrono_literals;
using Clock = Movie::MoviePlayer::Clock;

namespace
{

/// How long the decoding thread is given before a test fails. Far more than it
/// takes, for a machine running every other test at once.
constexpr std::chrono::seconds kPatience{20};

constexpr Mondrian::TextureId kMovie{7};
const Core::AssetId kMovieAsset = Core::DerivedAssetId("ui/movie.mpg");
constexpr Mondrian::TextureId kOther{8};

/// How long one picture of the fixtures is shown.
constexpr std::chrono::milliseconds kPictureTime{40};

std::shared_ptr<const Movie::MovieFile> Fixture(std::string_view name)
{
    std::ifstream file(std::filesystem::path{ASSISI_MOVIE_FIXTURE_DIR} / name, std::ios::binary);
    const std::vector<char> chars{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    std::expected<Movie::MovieFile, Core::AssetError> movie = Movie::ReadMovie(std::as_bytes(std::span{chars}));
    REQUIRE(movie.has_value());
    return std::make_shared<const Movie::MovieFile>(std::move(*movie));
}

/// The last picture of the fixture @p name.
std::vector<unsigned char> LastPicture(std::string_view name)
{
    const std::shared_ptr<const Movie::MovieFile> movie = Fixture(name);
    const std::unique_ptr<Movie::MovieReader> reader = Movie::OpenMovie(*movie);
    REQUIRE(reader != nullptr);
    // Copied as it goes, since nothing is left to copy after the end.
    Image::DecodedImage picture;
    while (reader->Next())
    {
        reader->CopyTo(picture);
    }
    return picture.mips.front();
}

Mondrian::DrawList Drawing(Mondrian::TextureId texture)
{
    const Mondrian::Rect rect{.x = 0.f, .y = 0.f, .width = 10.f, .height = 10.f};
    Mondrian::DrawList list;
    list.Quad(rect).Texture(texture, Mondrian::Rect{.x = 0.f, .y = 0.f, .width = 1.f, .height = 1.f});
    list.Finalize();
    return list;
}

/// Counts what is asked of it.
class CountingOutput final : public Audio::SoundOutput
{
  public:
    [[nodiscard]] std::optional<Audio::BusId> FindBus(std::string_view) const override { return std::nullopt; }

    [[nodiscard]] std::expected<Audio::SoundHandle, Audio::AudioError> Claim(std::shared_ptr<const Audio::PcmClip> clip,
                                                                             Audio::BusId bus) override
    {
        ++claimed;
        lastClip = std::move(clip);
        lastBus = bus;
        if (full)
        {
            return std::unexpected(Audio::AudioError::TooManySounds);
        }
        return Audio::SoundHandle{.index = claimed, .generation = 1};
    }

    void Play(Audio::SoundHandle) override { ++played; }
    void SetVolume(Audio::SoundHandle, float) override {}
    void SetLooping(Audio::SoundHandle, bool looping) override { loops = looping; }
    void SetStart(Audio::SoundHandle, double seconds) override { start = seconds; }
    void SetPlacement(Audio::SoundHandle, const std::optional<Audio::SoundPlacement> &) override {}
    void Pause(Audio::SoundHandle) override {}
    void Resume(Audio::SoundHandle) override {}
    void Hold(Audio::SoundHandle) override { ++held; }
    void Stop(Audio::SoundHandle) override { ++stopped; }
    [[nodiscard]] bool IsFinished(Audio::SoundHandle) const override { return false; }

    std::shared_ptr<const Audio::PcmClip> lastClip;
    std::optional<Audio::BusId> lastBus;
    double start = -1.0;
    std::uint32_t claimed = 0;
    std::uint32_t played = 0;
    std::uint32_t held = 0;
    std::uint32_t stopped = 0;
    bool loops = false;
    bool full = false;
};

/// A UI with one movie in it, and the pictures it was given.
struct Shown
{
    explicit Shown(std::string_view fixture) { movies.Add(kMovie, kMovieAsset, Fixture(fixture)); }

    /// Draws @p texture and updates at @p now until @p done or patience runs out.
    bool DrawUntil(Mondrian::TextureId texture, Clock::time_point now, const std::function<bool()> &done)
    {
        const Clock::time_point giveUp = Clock::now() + kPatience;
        while (Clock::now() < giveUp)
        {
            Draw(texture, now);
            if (done())
            {
                return true;
            }
            std::this_thread::sleep_for(1ms);
        }
        return false;
    }

    void Draw(Mondrian::TextureId texture, Clock::time_point now)
    {
        movies.NoteDrawn(Drawing(texture));
        movies.Update(now, &sounds);
    }

    [[nodiscard]] std::uint32_t LastWidth() const { return pictures.empty() ? 0 : pictures.back().width; }

    std::vector<Image::DecodedImage> pictures;
    CountingOutput sounds;
    App::UiMovies movies{[this](Mondrian::TextureId texture, const Image::DecodedImage &picture)
                         {
                             CHECK(texture == kMovie);
                             pictures.push_back(picture);
                         }};
};

constexpr std::uint32_t kMovieWidth = 48;

} // namespace

TEST_CASE("UI movies: one nothing draws is a single see-through pixel and does not play")
{
    Shown shown{"silent.mpg"};
    REQUIRE(shown.pictures.size() == 1);
    CHECK(shown.LastWidth() == 1);
    CHECK(shown.pictures.back().mips.front() == std::vector<unsigned char>{0, 0, 0, 0});
    std::this_thread::sleep_for(20ms);
    shown.Draw(kOther, Clock::now());
    CHECK(shown.pictures.size() == 1);
}

TEST_CASE("UI movies: one that is drawn plays, and says which lists show its new picture")
{
    Shown shown{"silent.mpg"};
    const Clock::time_point start = Clock::now();
    REQUIRE(shown.DrawUntil(kMovie, start, [&shown] { return shown.LastWidth() == kMovieWidth; }));
    CHECK(shown.movies.ChangedIn(Drawing(kMovie)));
    CHECK_FALSE(shown.movies.ChangedIn(Drawing(kOther)));

    shown.Draw(kMovie, start);
    CHECK_FALSE(shown.movies.ChangedIn(Drawing(kMovie)));

    const std::size_t before = shown.pictures.size();
    CHECK(shown.DrawUntil(kMovie, start + kPictureTime + 1ms,
                          [&shown, before] { return shown.pictures.size() > before; }));
}

TEST_CASE("UI movies: one no longer drawn gives its memory back, and starts over when drawn again")
{
    Shown shown{"silent.mpg"};
    const Clock::time_point start = Clock::now();
    REQUIRE(shown.DrawUntil(kMovie, start, [&shown] { return shown.LastWidth() == kMovieWidth; }));
    const std::vector<unsigned char> first = shown.pictures.back().mips.front();
    const std::size_t before = shown.pictures.size();
    REQUIRE(shown.DrawUntil(kMovie, start + kPictureTime + 1ms,
                            [&shown, before] { return shown.pictures.size() > before; }));
    CHECK(shown.pictures.back().mips.front() != first);

    shown.Draw(kOther, start + 2 * kPictureTime);
    CHECK(shown.LastWidth() == 1);
    const std::size_t stopped = shown.pictures.size();
    shown.Draw(kOther, start + 3 * kPictureTime);
    CHECK(shown.pictures.size() == stopped);

    REQUIRE(shown.DrawUntil(kMovie, start + 4 * kPictureTime, [&shown] { return shown.LastWidth() == kMovieWidth; }));
    CHECK(shown.pictures.back().mips.front() == first);
}

TEST_CASE("UI movies: its sound loops on the music bus for as long as it is drawn")
{
    Shown shown{"tone.mpg"};
    const Clock::time_point start = Clock::now();
    REQUIRE(shown.DrawUntil(kMovie, start, [&shown] { return shown.sounds.played == 1; }));
    CHECK(shown.LastWidth() == kMovieWidth);
    CHECK(shown.sounds.loops);
    CHECK(shown.sounds.lastBus == Audio::ToBusId(Audio::DefaultBus::Music));

    const std::uint32_t held = shown.sounds.held;
    shown.Draw(kMovie, start);
    CHECK(shown.sounds.held == held + 1);
    CHECK(shown.sounds.claimed == 1);

    shown.Draw(kOther, start);
    CHECK(shown.sounds.stopped == 1);
    CHECK(shown.sounds.held == held + 1);

    CHECK(shown.DrawUntil(kMovie, start, [&shown] { return shown.sounds.played == 2; }));
}

TEST_CASE("UI movies: a sound an emitter has leaves the music bus, and comes back where the picture is")
{
    Shown shown{"tone.mpg"};
    const Clock::time_point start = Clock::now();
    CHECK_FALSE(shown.movies.PositionOf(kMovieAsset, start).has_value());
    REQUIRE(shown.DrawUntil(kMovie, start, [&shown] { return shown.sounds.played == 1; }));
    CHECK(shown.sounds.start == 0.0);
    CHECK(shown.movies.PositionOf(kMovieAsset, start + 1500ms) == doctest::Approx(1.5));

    shown.movies.NoteEmitter(kMovieAsset, nullptr);
    shown.Draw(kMovie, start + 1s);
    CHECK(shown.sounds.stopped == 1);
    shown.movies.NoteEmitter(kMovieAsset, nullptr);
    shown.Draw(kMovie, start + 2s);
    CHECK(shown.sounds.claimed == 1);
    CHECK(shown.sounds.stopped == 1);

    shown.Draw(kMovie, start + 3s);
    CHECK(shown.sounds.played == 2);
    CHECK(shown.sounds.start == doctest::Approx(3.0));

    shown.Draw(kOther, start + 4s);
    CHECK_FALSE(shown.movies.PositionOf(kMovieAsset, start + 4s).has_value());
}

TEST_CASE("UI movies: an emitter there from the start hands its sound over when it goes")
{
    Shown shown{"tone.mpg"};
    const std::shared_ptr<const Audio::PcmClip> clip = std::make_shared<const Audio::PcmClip>();
    const Clock::time_point start = Clock::now();
    // Before the first draw, which may already have a picture to show.
    shown.movies.NoteEmitter(kMovieAsset, clip);
    REQUIRE(shown.DrawUntil(kMovie, start,
                            [&shown, &clip]
                            {
                                shown.movies.NoteEmitter(kMovieAsset, clip);
                                return shown.LastWidth() == kMovieWidth;
                            }));
    CHECK(shown.sounds.claimed == 0);

    shown.Draw(kMovie, start + 1s);
    CHECK(shown.sounds.claimed == 0);
    shown.Draw(kMovie, start + 1s);
    CHECK(shown.sounds.played == 1);
    CHECK(shown.sounds.lastClip == clip);
    CHECK(shown.sounds.start == doctest::Approx(1.0));
}

TEST_CASE("UI movies: one there is no room for the sound of asks once and stops no other")
{
    Shown shown{"tone.mpg"};
    shown.sounds.full = true;
    const Clock::time_point start = Clock::now();
    REQUIRE(shown.DrawUntil(kMovie, start, [&shown] { return shown.sounds.claimed == 1; }));
    shown.Draw(kMovie, start);
    CHECK(shown.sounds.claimed == 1);
    shown.Draw(kOther, start);
    CHECK(shown.sounds.held == 0);
    CHECK(shown.sounds.stopped == 0);
}

TEST_CASE("UI movies: without a device a movie plays silently")
{
    Shown shown{"tone.mpg"};
    const Clock::time_point start = Clock::now();
    const Clock::time_point giveUp = start + kPatience;
    while (shown.LastWidth() != kMovieWidth && Clock::now() < giveUp)
    {
        shown.movies.NoteDrawn(Drawing(kMovie));
        shown.movies.Update(start, nullptr);
        std::this_thread::sleep_for(1ms);
    }
    CHECK(shown.LastWidth() == kMovieWidth);
    CHECK(shown.sounds.claimed == 0);
}

TEST_CASE("UI movies: one that plays once holds its last picture, and starts over the time after")
{
    Shown shown{"silent.mpg"};
    const std::chrono::duration<double> length{shown.movies.MovieIn(kMovie)->seconds};
    const Clock::duration almost = std::chrono::duration_cast<Clock::duration>(length) - kPictureTime / 2;
    const Clock::duration after = almost + kPictureTime;
    const std::vector<unsigned char> last = LastPicture("silent.mpg");
    const std::function<bool()> showsLast = [&shown, &last] { return shown.pictures.back().mips.front() == last; };

    shown.movies.PlayOnceNext(kMovie);
    const Clock::time_point start = Clock::now();
    REQUIRE(shown.DrawUntil(kMovie, start, [&shown] { return shown.LastWidth() == kMovieWidth; }));
    const std::vector<unsigned char> first = shown.pictures.back().mips.front();
    REQUIRE(first != last);
    REQUIRE(shown.DrawUntil(kMovie, start + almost, showsLast));
    const std::size_t held = shown.pictures.size();
    std::this_thread::sleep_for(50ms);
    shown.Draw(kMovie, start + after);
    shown.Draw(kMovie, start + 1h);
    CHECK(shown.pictures.size() == held);

    shown.Draw(kOther, start);
    const Clock::time_point again = Clock::now();
    REQUIRE(shown.DrawUntil(kMovie, again, [&shown] { return shown.LastWidth() == kMovieWidth; }));
    REQUIRE(shown.DrawUntil(kMovie, again + almost, showsLast));
    CHECK(shown.DrawUntil(kMovie, again + after,
                          [&shown, &first] { return shown.pictures.back().mips.front() == first; }));
}

TEST_CASE("UI movies: the sound of one that plays once does not start over")
{
    Shown shown{"tone.mpg"};
    shown.movies.PlayOnceNext(kMovie);
    REQUIRE(shown.DrawUntil(kMovie, Clock::now(), [&shown] { return shown.sounds.played == 1; }));
    CHECK_FALSE(shown.sounds.loops);
}

TEST_CASE("UI movies: when a device opens while a movie plays, the sound joins in where the picture is")
{
    for (const bool once : {false, true})
    {
        Shown shown{"tone.mpg"};
        const double length = shown.movies.MovieIn(kMovie)->seconds;
        if (once)
        {
            shown.movies.PlayOnceNext(kMovie);
        }
        const Clock::time_point start = Clock::now();
        const Clock::time_point giveUp = start + kPatience;
        while (shown.LastWidth() != kMovieWidth && Clock::now() < giveUp)
        {
            shown.movies.NoteDrawn(Drawing(kMovie));
            shown.movies.Update(start, nullptr);
            std::this_thread::sleep_for(1ms);
        }
        REQUIRE(shown.LastWidth() == kMovieWidth);
        const std::chrono::milliseconds wait{static_cast<std::int64_t>(length * 500.0)};
        shown.Draw(kMovie, start + wait);
        CHECK(shown.sounds.played == 1);
        CHECK(shown.sounds.start == doctest::Approx(length / 2.0).epsilon(0.01));
    }
}

TEST_CASE("UI movies: a device that opens after a movie has played once plays none of its sound")
{
    Shown shown{"tone.mpg"};
    const double length = shown.movies.MovieIn(kMovie)->seconds;
    shown.movies.PlayOnceNext(kMovie);
    const Clock::time_point start = Clock::now();
    const Clock::time_point giveUp = start + kPatience;
    while (shown.LastWidth() != kMovieWidth && Clock::now() < giveUp)
    {
        shown.movies.NoteDrawn(Drawing(kMovie));
        shown.movies.Update(start, nullptr);
        std::this_thread::sleep_for(1ms);
    }
    REQUIRE(shown.LastWidth() == kMovieWidth);
    shown.Draw(kMovie, start + std::chrono::milliseconds{static_cast<std::int64_t>(length * 1000.0) + 100});
    CHECK(shown.sounds.claimed == 0);
}

TEST_CASE("UI movies: another UI goes on with what one plays, with the same picture and the same sound")
{
    constexpr Mondrian::TextureId kThere{3};
    Shown from{"tone.mpg"};
    std::vector<Image::DecodedImage> pictures;
    App::UiMovies to{[&pictures](Mondrian::TextureId, const Image::DecodedImage &picture)
                     { pictures.push_back(picture); }};
    to.Add(kThere, kMovieAsset, Fixture("tone.mpg"));

    const Clock::time_point start = Clock::now();
    REQUIRE(from.DrawUntil(kMovie, start, [&from] { return from.sounds.played == 1; }));
    const std::vector<unsigned char> shown = from.pictures.back().mips.front();
    to.TakeOver(from.movies);
    CHECK(pictures.back().mips.front() == shown);
    CHECK_FALSE(from.movies.PositionIn(kMovie, start + 1s).has_value());
    CHECK(to.PositionIn(kThere, start + 1s) == doctest::Approx(1.0));

    // The first has nothing left to stop, and the second starts no other sound.
    from.Draw(kOther, start);
    CHECK(from.sounds.stopped == 0);
    const std::uint32_t held = from.sounds.held;
    to.NoteDrawn(Drawing(kThere));
    to.Update(start, &from.sounds);
    CHECK(from.sounds.claimed == 1);
    CHECK(from.sounds.held == held + 1);
    to.Update(start, &from.sounds);
    CHECK(from.sounds.stopped == 1);

    // Drawn again, the first plays anew and has a sound of its own.
    CHECK(from.DrawUntil(kMovie, start, [&from] { return from.sounds.played == 2; }));
}

TEST_CASE("UI movies: what the other UI does not have stays where it is")
{
    Shown from{"tone.mpg"};
    App::UiMovies to{[](Mondrian::TextureId, const Image::DecodedImage &) {}};
    const Clock::time_point start = Clock::now();
    REQUIRE(from.DrawUntil(kMovie, start, [&from] { return from.sounds.played == 1; }));
    to.TakeOver(from.movies);
    CHECK(from.movies.PositionIn(kMovie, start).has_value());
    from.Draw(kOther, start);
    CHECK(from.sounds.stopped == 1);
}

TEST_CASE("UI movies: a UI whose movie was taken over goes on showing each new picture of it")
{
    constexpr Mondrian::TextureId kThere{3};
    Shown from{"silent.mpg"};
    std::vector<Image::DecodedImage> pictures;
    App::UiMovies to{[&pictures](Mondrian::TextureId, const Image::DecodedImage &picture)
                     { pictures.push_back(picture); }};
    to.Add(kThere, kMovieAsset, Fixture("silent.mpg"));
    const Clock::time_point start = Clock::now();
    REQUIRE(from.DrawUntil(kMovie, start, [&from] { return from.LastWidth() == kMovieWidth; }));
    to.TakeOver(from.movies);

    const std::size_t before = pictures.size();
    const Clock::time_point giveUp = Clock::now() + kPatience;
    while (pictures.size() == before && Clock::now() < giveUp)
    {
        std::this_thread::sleep_for(1ms);
        to.NoteDrawn(Drawing(kThere));
        to.Update(start + kPictureTime + 1ms, nullptr);
    }
    REQUIRE(pictures.size() > before);
    const std::size_t shown = from.pictures.size();
    from.movies.Mirror(to);
    CHECK(from.pictures.size() == shown + 1);
    CHECK(from.pictures.back().mips.front() == pictures.back().mips.front());
    CHECK(from.movies.ChangedIn(Drawing(kMovie)));

    to.NoteDrawn(Drawing(kThere));
    to.Update(start + kPictureTime + 1ms, nullptr);
    from.movies.Mirror(to);
    CHECK(from.pictures.size() == shown + 1);
    CHECK_FALSE(from.movies.ChangedIn(Drawing(kMovie)));
}
