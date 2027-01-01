/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestSplashConfig.cpp
/// @brief A game's list of start-up screens is read as it is written, and a game
/// without one shows none.

#include <doctest/doctest.h>

#include <Assisi/App/SplashConfig.hpp>
#include <Assisi/Core/AssetSystem.hpp>
#include <Assisi/Core/ConfigReader.hpp>

#include <filesystem>
#include <fstream>
#include <string_view>
#include <utility>

using namespace Assisi;
using App::SplashConfig;

namespace
{

/// An asset root holding @p document as its start-up screens, read as text; with
/// an empty one, a root that has none.
class SplashRoot
{
public:
    explicit SplashRoot(std::string_view document) : _previous(Core::SetConfigReader(Core::ReadTextConfig))
    {
        std::filesystem::remove_all(_root);
        std::filesystem::create_directories(_root / "config");
        if (!document.empty())
        {
            std::ofstream(_root / App::kSplashConfigPath) << document;
        }
        REQUIRE(Core::AssetSystem::SetRoot(_root).has_value());
    }
    ~SplashRoot()
    {
        Core::SetConfigReader(std::move(_previous));
        std::filesystem::remove_all(_root);
    }
    SplashRoot(const SplashRoot &) = delete;
    SplashRoot &operator=(const SplashRoot &) = delete;
    SplashRoot(SplashRoot &&) = delete;
    SplashRoot &operator=(SplashRoot &&) = delete;

private:
    std::filesystem::path _root = std::filesystem::temp_directory_path() / "assisi-splash-config";
    Core::ConfigReader _previous;
};

} // namespace

TEST_CASE("SplashConfig: the screens are listed in the order they are written")
{
    const SplashRoot root(R"({
        "version": 1, "type": "SplashConfig",
        "launchScreens": [ { "file": "splash/a.png", "seconds": 1.5 } ],
        "splashScreens": [ { "file": "splash/b.amdn", "seconds": 4 }, { "file": "splash/c.png" } ],
        "loadingScreen": "ui/Loading.amdn",
        "messages": { "graphics": "Warming up", "levelFile": "Unfolding the map" },
        "shaderNames": [ { "shader": "clouds", "name": "cotton wool" } ]
    })");
    const SplashConfig config = SplashConfig::Load();

    REQUIRE(config.launchScreens.size() == 1);
    CHECK(config.launchScreens[0].file.View() == "splash/a.png");
    CHECK(config.launchScreens[0].seconds == doctest::Approx(1.5));
    REQUIRE(config.splashScreens.size() == 2);
    CHECK(config.splashScreens[0].file.View() == "splash/b.amdn");
    CHECK(config.splashScreens[1].file.View() == "splash/c.png");
    CHECK(config.splashScreens[1].seconds == doctest::Approx(App::SplashEntry{}.seconds));
    CHECK(config.loadingScreen.View() == "ui/Loading.amdn");
    CHECK(config.messages.graphics.View() == "Warming up");
    CHECK(config.messages.level.View() == App::StartupMessages{}.level.View());
    CHECK(config.messages.levelFile.View() == "Unfolding the map");
    REQUIRE(config.shaderNames.size() == 1);
    CHECK(config.shaderNames[0].shader.View() == "clouds");
    CHECK(config.shaderNames[0].name.View() == "cotton wool");
    CHECK(config.ShowsAnything());
}

TEST_CASE("SplashConfig: a movie can loop, and one can be the transition")
{
    const SplashRoot root(R"({
        "version": 1, "type": "SplashConfig",
        "launchScreens": [ { "file": "splash/a.webp", "loop": true }, { "file": "splash/b.amov" } ],
        "transition": "splash/open.webp"
    })");
    const SplashConfig config = SplashConfig::Load();
    REQUIRE(config.launchScreens.size() == 2);
    CHECK(config.launchScreens[0].loop);
    CHECK_FALSE(config.launchScreens[1].loop);
    CHECK(config.transition.View() == "splash/open.webp");
    CHECK(SplashConfig{}.transition.View().empty());
}

TEST_CASE("SplashConfig: a screen with no time lasts as long as its movie, or as a still one does")
{
    App::SplashEntry entry;
    CHECK(App::SecondsShown(entry, 7.5) == doctest::Approx(7.5));
    CHECK(App::SecondsShown(entry, 0.0) == doctest::Approx(App::kStillSeconds));

    entry.seconds = 3.f;
    CHECK(App::SecondsShown(entry, 7.5) == doctest::Approx(3.0));
    CHECK(App::SecondsShown(entry, 0.0) == doctest::Approx(3.0));

    entry.seconds = 0.f;
    CHECK(App::SecondsShown(entry, 7.5) == 0.0);
}

TEST_CASE("SplashConfig: a game without the file, or with one that is broken, shows nothing")
{
    {
        const SplashRoot root("");
        CHECK_FALSE(SplashConfig::Load().ShowsAnything());
    }
    {
        // Broken after a part that reads, which must not be shown on its own.
        const SplashRoot root(R"({ "version": 1, "type": "SplashConfig",
            "launchScreens": [ { "file": "splash/a.png" } ], "loadingScreen": 3 })");
        CHECK_FALSE(SplashConfig::Load().ShowsAnything());
    }
}

TEST_CASE("SplashConfig: any one kind of screen is something to show")
{
    CHECK_FALSE(SplashConfig{}.ShowsAnything());

    SplashConfig launch;
    launch.launchScreens.emplace_back();
    CHECK(launch.ShowsAnything());

    SplashConfig splash;
    splash.splashScreens.emplace_back();
    CHECK(splash.ShowsAnything());

    SplashConfig loading;
    loading.loadingScreen.Assign("ui/Loading.amdn");
    CHECK(loading.ShowsAnything());
}
