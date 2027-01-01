/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
/// @file TestStartupProgress.cpp
/// @brief What a starting game tells the player it is doing.
#include <doctest/doctest.h>

#include <Assisi/App/StartupProgress.hpp>

#include <set>
#include <string>
#include <vector>

using namespace Assisi;
using App::GraphicsWork;
using App::LevelLoadStatus;
using App::LevelLoadStep;
using App::StartupProgress;
using App::StartupStatus;
using Tasks = Core::TaskGroup::Progress;

namespace
{

/// Longer than one line is shown.
constexpr double kNextLine = StartupProgress::kLineSeconds + 0.01;
constexpr double kMoment = 0.01;

std::string DetailAfter(StartupProgress &progress, double seconds)
{
    StartupStatus status;
    progress.Update(seconds, status);
    return std::string{status.detail.View()};
}

/// Every line shown over enough turns for each to have come up.
std::set<std::string> LinesShown(StartupProgress &progress)
{
    constexpr int kTurns = 12;
    std::set<std::string> lines;
    for (int turn = 0; turn < kTurns; ++turn)
    {
        lines.insert(DetailAfter(progress, kNextLine));
    }
    return lines;
}

/// A start whose level is loaded, so that only the graphics have lines.
StartupProgress WithLevelReady(const std::vector<App::ShaderName> &names = {})
{
    StartupProgress progress({}, names);
    progress.NoteLevel({.progress = 1.f, .step = LevelLoadStep::Ready});
    return progress;
}

} // namespace

TEST_CASE("StartupProgress: what is unfinished takes turns, under names a player knows")
{
    StartupProgress progress = WithLevelReady();
    progress.NoteGraphics(
        GraphicsWork::Scene,
        Tasks{.unfinished = {"terrain-lit", "terrain-kept", "clouds", "pp-fxaa"}, .finished = 16, .total = 20});
    CHECK(LinesShown(progress) == std::set<std::string>{"Compiling shaders: Terrain Lighting (16 of 20)",
                                                        "Compiling shaders: Volumetric Clouds (16 of 20)",
                                                        "Compiling shaders: Visual Effects (16 of 20)"});
}

TEST_CASE("StartupProgress: a line stays for its time, with its numbers kept up to date")
{
    StartupProgress progress = WithLevelReady();
    progress.NoteGraphics(GraphicsWork::Scene, Tasks{.unfinished = {"sky", "clouds"}, .finished = 3, .total = 5});
    CHECK(DetailAfter(progress, kMoment) == "Compiling shaders: Sky and Atmosphere (3 of 5)");
    progress.NoteGraphics(GraphicsWork::Scene, Tasks{.unfinished = {"sky", "clouds"}, .finished = 4, .total = 6});
    CHECK(DetailAfter(progress, kMoment) == "Compiling shaders: Sky and Atmosphere (4 of 6)");
    CHECK(DetailAfter(progress, kNextLine) == "Compiling shaders: Volumetric Clouds (4 of 6)");
}

TEST_CASE("StartupProgress: a line whose work is finished gives way at once")
{
    StartupProgress progress = WithLevelReady();
    progress.NoteGraphics(GraphicsWork::Scene, Tasks{.unfinished = {"sky", "clouds"}, .finished = 0, .total = 2});
    CHECK(DetailAfter(progress, kMoment) == "Compiling shaders: Sky and Atmosphere (0 of 2)");
    progress.NoteGraphics(GraphicsWork::Scene, Tasks{.unfinished = {"clouds"}, .finished = 1, .total = 2});
    CHECK(DetailAfter(progress, kMoment) == "Compiling shaders: Volumetric Clouds (1 of 2)");
}

TEST_CASE("StartupProgress: the graphics and the level take turns")
{
    StartupProgress progress({}, {});
    progress.NoteGraphics(GraphicsWork::Device, Tasks{.unfinished = {"graphics-device"}, .finished = 0, .total = 1});
    CHECK(LinesShown(progress) == std::set<std::string>{"Waking up the graphics card", "Reading the level"});
}

TEST_CASE("StartupProgress: each step of the level has its words")
{
    StartupProgress progress({}, {});
    progress.NoteGraphicsReady();
    CHECK(DetailAfter(progress, kMoment) == "Reading the level");
    progress.NoteLevel({.progress = 0.4f, .step = LevelLoadStep::Physics});
    CHECK(DetailAfter(progress, kMoment) == "Building the world");
    progress.NoteLevel({.loaded = 34, .asked = 80, .progress = 0.7f, .step = LevelLoadStep::Assets});
    CHECK(DetailAfter(progress, kMoment) == "Loading models and textures (34 of 80)");
    progress.NoteLevel({.loaded = 80, .asked = 80, .progress = 0.9f, .step = LevelLoadStep::Ground});
    CHECK(DetailAfter(progress, kMoment) == "Building the ground");
    progress.NoteLevel({.loaded = 80, .asked = 80, .progress = 1.f, .step = LevelLoadStep::Ready});
    CHECK(DetailAfter(progress, kMoment) == "Starting the game");

    // What a level manager with nothing pending says, once the level is entered.
    progress.NoteLevel({});
    CHECK(DetailAfter(progress, kMoment) == "Starting the game");
}

TEST_CASE("StartupProgress: a game's own words and names come first")
{
    App::StartupMessages messages;
    messages.shaders = Core::TrivialString<64>{"{part}, {total} in all, {part}"};
    const std::vector<App::ShaderName> names{
        {.shader = Core::TrivialString<32>{"clouds"}, .name = Core::TrivialString<64>{"cotton wool"}},
        {.shader = Core::TrivialString<32>{"other"}, .name = Core::TrivialString<64>{"magic"}}};
    StartupProgress progress(messages, names);
    progress.NoteLevel({.progress = 1.f, .step = LevelLoadStep::Ready});
    progress.NoteGraphics(GraphicsWork::Scene,
                          Tasks{.unfinished = {"clouds", "sky", "pp-fxaa"}, .finished = 0, .total = 3});
    CHECK(LinesShown(progress) == std::set<std::string>{"cotton wool, 3 in all, cotton wool",
                                                        "Sky and Atmosphere, 3 in all, Sky and Atmosphere",
                                                        "magic, 3 in all, magic"});
}

TEST_CASE("StartupProgress: progress runs from nothing to all of it and never goes back")
{
    StartupProgress progress({}, {});
    StartupStatus status;
    progress.Update(kMoment, status);
    CHECK(status.progress == 0.f);

    progress.NoteGraphics(GraphicsWork::Scene, Tasks{.unfinished = {"sky"}, .finished = 3, .total = 4});
    progress.NoteLevel({.loaded = 5, .asked = 10, .progress = 0.75f, .step = LevelLoadStep::Assets});
    progress.Update(kMoment, status);
    const StartupStatus before = status;
    CHECK(before.graphicsProgress > 0.f);
    CHECK(before.graphicsProgress < 100.f);
    CHECK(before.levelProgress == doctest::Approx(75.f));
    CHECK(before.progress == doctest::Approx((before.graphicsProgress + before.levelProgress) / 2.f));

    // Both found more to do.
    progress.NoteGraphics(GraphicsWork::Scene, Tasks{.unfinished = {"sky", "clouds"}, .finished = 3, .total = 8});
    progress.NoteLevel({.loaded = 5, .asked = 40, .progress = 0.56f, .step = LevelLoadStep::Assets});
    progress.Update(kMoment, status);
    CHECK(status.graphicsProgress == before.graphicsProgress);
    CHECK(status.levelProgress == before.levelProgress);

    progress.NoteGraphicsReady();
    progress.NoteLevel({.loaded = 40, .asked = 40, .progress = 1.f, .step = LevelLoadStep::Ready});
    progress.Update(kMoment, status);
    CHECK(status.progress == doctest::Approx(100.f));
}

TEST_CASE("StartupProgress: the sweep moves while nothing else does, and starts over")
{
    StartupProgress progress({}, {});
    StartupStatus status;
    progress.Update(StartupProgress::kSweepSeconds * 0.25, status);
    const float early = status.sweep.x;
    progress.Update(StartupProgress::kSweepSeconds * 0.5, status);
    CHECK(status.sweep.x > early);
    CHECK(status.sweep.x < 100.f);
    progress.Update(StartupProgress::kSweepSeconds * 0.5, status);
    CHECK(status.sweep.x == doctest::Approx(early));
}

TEST_CASE("LoadTally: counts loads that start while others end")
{
    App::LoadTally tally;
    CHECK(tally.Fraction() == 1.f);
    tally.Note(4);
    CHECK(tally.Asked() == 4);
    CHECK(tally.Loaded() == 0);
    tally.Note(1);
    CHECK(tally.Loaded() == 3);
    // A mesh that loaded asked for two materials.
    tally.Note(3);
    CHECK(tally.Asked() == 6);
    CHECK(tally.Loaded() == 3);
    CHECK(tally.Fraction() == doctest::Approx(0.5f));
    tally.Note(0);
    CHECK(tally.Loaded() == 6);
}
